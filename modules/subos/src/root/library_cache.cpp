module luban.subos.library_cache;

import std;
import luban.platform;
import luban.okelf;
import luban.platform.root_mount;
import nlohmann.json;
import luban.sha.sha256;

namespace luban::subos::library_cache {
namespace {

std::expected<std::string, std::string> read_cache(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
        return std::unexpected("library cache is not a regular file: " + path.string());
    if (fs::file_size(path, ec) > 128 * 1024 * 1024 || ec)
        return std::unexpected("library cache size cannot be read or exceeds 128 MiB");
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::unexpected("cannot read library cache: " + path.string());
    std::string bytes;
    try { bytes.assign(std::istreambuf_iterator<char>(input), {}); }
    catch (const std::exception& error) { return std::unexpected(error.what()); }
    if (input.bad() || bytes.size() < 32 || (!bytes.starts_with("glibc-ld.so.cache") && !bytes.starts_with("ld.so-1.7.0")))
        return std::unexpected("library cache has an unknown format: " + path.string());
    return bytes;
}

std::expected<void, std::string> check_ownership(const fs::path& record,
                                                const std::string& digest) {
    std::error_code ec;
    const auto status = fs::symlink_status(record, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected("cannot inspect library cache ownership: " + ec.message());
    if (status.type() == fs::file_type::not_found) {
        if (digest.empty()) return {};
        return std::unexpected("existing library cache has no xlings ownership record; it is left alone");
    }
    if (!fs::is_regular_file(status))
        return std::unexpected("library cache ownership record is not a regular file");
    if (fs::file_size(record, ec) > 16 * 1024 || ec)
        return std::unexpected("library cache ownership record cannot be read or is too large");
    std::ifstream input(record, std::ios::binary);
    if (!input) return std::unexpected("cannot read library cache ownership record");
    const auto document = nlohmann::json::parse(input, nullptr, false);
    if (input.bad() || !document.is_object() || !document.contains("format")
        || !document["format"].is_number_integer() || document["format"] != 1)
        return std::unexpected("invalid library cache ownership record");
    for (const auto key : {"previous", "next"}) {
        const auto field = document.find(key);
        if (field == document.end() || !field->is_string())
            return std::unexpected("invalid library cache ownership digest");
        const auto value = field->get<std::string>();
        if (!value.empty() && (value.size() != 64 || !std::ranges::all_of(value, [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            }))) return std::unexpected("invalid library cache ownership digest");
    }
    if (!digest.empty() && document["previous"] != digest && document["next"] != digest)
        return std::unexpected("library cache was changed outside xlings; it is left alone");
    return {};
}

// How the cache names a library's processor (glibc sysdeps/generic/ldconfig.h, with the file type
// FLAG_ELF_LIBC6); nothing for one whose loader this subsystem has no root for.
std::optional<std::uint32_t> flags_of(const luban::okelf::Library& library) {
    constexpr std::uint32_t kLibc6 = 0x0003;
    constexpr std::uint16_t k386 = 3, kX86_64 = 62, kAarch64 = 183, kRiscv = 243, kLoongarch = 258;
    const bool wide = library.bits == 64;
    switch (library.machine) {
    case k386:       return kLibc6;
    case kX86_64:    return kLibc6 | (wide ? 0x0300 : 0x0800);
    case kAarch64:   return wide ? std::optional(kLibc6 | 0x0a00) : std::nullopt;
    case kRiscv:     return kLibc6 | ((library.flags & 0x6) == 0x4 ? 0x1000 : 0x0f00);
    case kLoongarch: return kLibc6 | ((library.flags & 0x7) == 0x3 ? 0x1200 : 0x1100);
    default:         return std::nullopt;
    }
}

// The loader's order of names (glibc _dl_cache_libcmp): runs of digits by their value, a digit
// after everything else. The cache is searched by halving, so the order is the format's.
int compare_names(std::string_view a, std::string_view b) {
    const auto digit = [](std::string_view s) { return !s.empty() && s.front() >= '0' && s.front() <= '9'; };
    const auto number = [&](std::string_view& s) {
        int value = 0;
        for (; digit(s); s.remove_prefix(1)) value = static_cast<int>(static_cast<unsigned>(value) * 10u + static_cast<unsigned>(s.front() - '0'));
        return value;
    };
    while (!a.empty()) {
        if (digit(a) != digit(b)) return digit(a) ? 1 : -1;
        if (digit(a)) {
            if (const int x = number(a), y = number(b); x != y) return x < y ? -1 : 1;
            continue;
        }
        const auto x = static_cast<signed char>(a.front()), y = static_cast<signed char>(b.empty() ? '\0' : b.front());
        if (x != y) return x < y ? -1 : 1;
        a.remove_prefix(1);
        b.remove_prefix(1);
    }
    return b.empty() ? 0 : -1;
}

// The cache's order: names downward, then processors downward, then the variants of a processor by
// name, the baseline last.
bool before(const Entry& a, const Entry& b) {
    if (const int names = compare_names(b.name, a.name); names != 0) return names < 0;
    if (a.flags != b.flags) return a.flags > b.flags;
    if (a.hwcaps.empty() != b.hwcaps.empty()) return b.hwcaps.empty();
    return a.hwcaps < b.hwcaps;
}

// A file a loader may be asked for, by its name (glibc _dl_is_dso), and not one a package manager
// is writing.
bool is_library_name(std::string_view name) {
    if (name.contains(';') || name.contains(".#prelink#") || name.ends_with(".dpkg-new") || name.ends_with(".dpkg-tmp")) return false;
    return ((name.starts_with("lib") || name.starts_with("ld-")) && name.contains(".so"))
        || name.starts_with("ld.so.") || name.starts_with("ld64.so.");
}

// The names of a directory of the root, sorted; none when it is not one.
std::vector<std::string> names_in(const Sight& root, const fs::path& directory) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(root.outside(directory), ec), end; !ec && it != end; it.increment(ec))
        names.push_back(it->path().filename().string());
    std::ranges::sort(names);
    return names;
}

// The libraries of one directory (`shown` is how the root names it, `real` where it is), as the
// loader is asked for them: by the name each states (DT_SONAME), else by the file's; a link
// `libx.so` to a library whose stated name goes on (`libx.so.1`) also by its own.
void libraries_in(Sight& root, const fs::path& shown, const fs::path& real, const std::string& hwcaps, std::vector<Entry>& out) {
    std::map<std::pair<std::string, std::uint32_t>, std::string> found;
    for (const auto& file : names_in(root, real)) {
        if (!is_library_name(file)) continue;
        const auto target = root.real(real / file);
        if (!target) continue;
        const auto library = luban::okelf::library(root.outside(*target));
        const auto flags = library ? flags_of(*library) : std::nullopt;
        if (!flags) continue;
        const bool linked = *target != real / file;
        const auto& stated = library->soname.empty() ? file : library->soname;
        const auto& name = linked && file.ends_with(".so") && stated.starts_with(file) ? file : stated;
        // The file of that very name, else the one of the highest version.
        auto& chosen = found[{name, *flags}];
        if (chosen != name && (file == name || compare_names(chosen, file) < 0)) chosen = file;
    }
    for (const auto& [key, file] : found) out.push_back({key.first, (shown / file).generic_string(), key.second, hwcaps});
}

}  // namespace

// ── the root's paths ─────────────────────────────────────────────────

namespace {
bool within(const fs::path& directory, const fs::path& path) {
    return std::ranges::mismatch(directory, path).in1 == directory.end();
}
}  // namespace

Sight::Sight(fs::path root, fs::path usr, std::span<const Binding> bindings) : bindings_(bindings.begin(), bindings.end()) {
    bindings_.push_back({std::move(usr), "/usr"});
    bindings_.push_back({std::move(root), "/"});
    // Of one destination, the view's own before those two.
    std::ranges::stable_sort(bindings_, std::ranges::greater{}, [](const Binding& b) { return b.destination.generic_string().size(); });
}

fs::path Sight::outside(const fs::path& inside) const {
    const auto at = std::ranges::find_if(bindings_, [&](const Binding& b) { return within(b.destination, inside); });
    const auto rest = inside.lexically_relative(at->destination);
    return rest == "." ? at->source : at->source / rest;
}

std::optional<fs::path> Sight::follow(const fs::path& inside, int links) {
    if (!inside.has_relative_path()) return fs::path("/");
    const auto parent = inside.parent_path();
    auto known = directories_.find(parent);
    if (known == directories_.end()) known = directories_.emplace(parent, follow(parent, links)).first;
    if (!known->second) return std::nullopt;
    const auto directory = *known->second;
    const auto name = inside.filename();
    if (name.empty() || name == ".") return directory;
    if (name == "..") return directory.parent_path();
    const auto here = directory / name;
    // A mount point, and what leads to one, is there where the root runs, whether its tree has it or not.
    if (std::ranges::any_of(bindings_, [&](const Binding& b) { return within(here, b.destination); })) return here;
    std::error_code ec;
    const auto status = fs::symlink_status(outside(here), ec);
    if (!fs::exists(status)) return std::nullopt;
    if (!fs::is_symlink(status)) return here;
    const auto target = fs::read_symlink(outside(here), ec);
    if (ec || links >= 40) return std::nullopt;
    return follow(target.has_root_directory() ? target : directory / target, links + 1);
}

std::optional<fs::path> Sight::real(const fs::path& inside) { return follow(inside, 0); }

// ── what the loader is told ──────────────────────────────────────────

namespace {
constexpr std::string_view kSpace = " \t\r";

std::string_view trimmed(std::string_view line) {
    line = line.substr(0, line.find('#'));
    const auto first = line.find_first_not_of(kSpace);
    return first == line.npos ? std::string_view{} : line.substr(first, line.find_last_not_of(kSpace) - first + 1);
}

// The files `include <pattern>` names: one, or those of a directory that end as `*<suffix>` does.
std::vector<fs::path> included(const Sight& root, const fs::path& conf, std::string_view pattern) {
    const fs::path stated(pattern);
    const auto file = stated.has_root_directory() ? stated : conf.parent_path() / stated;
    const auto name = file.filename().string();
    if (!name.starts_with('*')) return {file};
    std::vector<fs::path> out;
    for (const auto& found : names_in(root, file.parent_path()))
        if (found.ends_with(std::string_view(name).substr(1))) out.push_back(file.parent_path() / found);
    return out;
}

void read_conf(const Sight& root, const fs::path& conf, int depth, std::vector<fs::path>& out) {
    const auto text = depth > 4 ? std::string{} : luban::platform::read_file(root.outside(conf)).value_or(std::string{});
    for (const auto part : std::views::split(text, '\n')) {
        const auto line = trimmed(std::string_view(part));
        if (line.empty() || line.starts_with("hwcap ")) continue;
        if (!line.starts_with("include ") && !line.starts_with("include\t")) {
            out.emplace_back(trimmed(line.substr(0, line.find('='))));   // `<directory>=<type>`: the type is no longer read
            continue;
        }
        for (const auto& file : included(root, conf, trimmed(line.substr(7)))) read_conf(root, file, depth + 1, out);
    }
}
}  // namespace

std::vector<fs::path> configured(const Sight& root, const fs::path& conf) {
    std::vector<fs::path> out;
    read_conf(root, conf, 0, out);
    return out;
}

std::vector<Entry> entries(Sight& root) {
    std::vector<fs::path> directories{"/usr/lib", "/usr/lib64"};
    directories.append_range(configured(root));
    std::vector<Entry> out;
    std::set<fs::path> seen;
    for (const auto& shown : directories) {
        const auto real = root.real(shown);
        if (!real || !seen.insert(*real).second) continue;   // one directory by two names is one
        libraries_in(root, shown, *real, {}, out);
        for (const auto& variant : names_in(root, *real / "glibc-hwcaps"))
            if (const auto at = root.real(*real / "glibc-hwcaps" / variant))
                libraries_in(root, shown / "glibc-hwcaps" / variant, *at, variant, out);
    }
    std::ranges::stable_sort(out, before);
    return out;
}

// ── the file ─────────────────────────────────────────────────────────

std::string encode(std::span<const Entry> entries) {
    constexpr std::size_t kHeader = 48, kEntry = 24;
    constexpr std::uint8_t kLittleEndian = 2;
    constexpr std::uint32_t kExtensions = 0xeaa42174, kHwcaps = 1;
    std::string out;
    const auto put = [&]<typename T>(T value) {
        for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8 * i))));
    };

    // Every string once; a place in the table is counted from the file's start.
    std::string strings;
    std::map<std::string, std::uint32_t, std::less<>> places;
    const auto place = [&](const std::string& text) {
        const auto [at, added] = places.try_emplace(text, static_cast<std::uint32_t>(kHeader + kEntry * entries.size() + strings.size()));
        if (added) strings.append(text).push_back('\0');
        return at->second;
    };
    std::set<std::string> variants;
    for (const auto& e : entries) {
        place(e.name);
        place(e.path);
        if (!e.hwcaps.empty()) variants.insert(e.hwcaps);
    }
    for (const auto& v : variants) place(v);
    const auto end = kHeader + kEntry * entries.size() + strings.size();
    const auto extensions = static_cast<std::uint32_t>((end + 3) / 4 * 4);

    out = "glibc-ld.so.cache1.1";
    put(static_cast<std::uint32_t>(entries.size()));
    put(static_cast<std::uint32_t>(strings.size()));
    put(kLittleEndian);
    out.append(3, '\0');
    put(variants.empty() ? std::uint32_t{0} : extensions);
    out.append(kHeader - out.size(), '\0');
    for (const auto& e : entries) {
        put(e.flags);
        put(place(e.name));
        put(place(e.path));
        put(std::uint32_t{0});
        // A variant by its number among the names below. The level of the processor its library was
        // built for is left at none: a loader takes a variant by its directory's name.
        put(e.hwcaps.empty() ? std::uint64_t{0}
                             : std::uint64_t{1} << 62 | static_cast<std::uint64_t>(std::distance(variants.begin(), variants.find(e.hwcaps))));
    }
    out += strings;
    if (variants.empty()) return out;
    out.append(extensions - out.size(), '\0');
    put(kExtensions);
    put(std::uint32_t{1});
    put(kHwcaps);
    put(std::uint32_t{0});
    put(extensions + 24);
    put(static_cast<std::uint32_t>(4 * variants.size()));
    for (const auto& v : variants) put(place(v));
    return out;
}

std::expected<bool, std::string> refresh(const fs::path& root, const fs::path& usr, std::span<const Binding> bindings) {
    try {
        std::error_code ec;
        Sight sight(root, usr, bindings);
        if (!sight.real("/usr/bin/ldconfig")) return false;
        const auto cache = root / "etc/ld.so.cache";
        const auto record = root / "etc/xlings/ldcache.json";
        std::string previous;
        const auto status = fs::symlink_status(cache, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            return std::unexpected("cannot inspect library cache: " + ec.message());
        const bool present = status.type() != fs::file_type::not_found;
        if (present) {
            const auto observed = read_cache(cache);
            if (!observed) return std::unexpected(observed.error());
            previous = luban::sha256::hex(*observed);
        }
        if (auto owned = check_ownership(record, previous); !owned) return std::unexpected(owned.error());
        for (const auto& directory : {cache.parent_path(), record.parent_path()}) {
            const auto state = fs::symlink_status(directory, ec);
            if (ec && ec != std::errc::no_such_file_or_directory)
                return std::unexpected("cannot inspect library cache directory: " + ec.message());
            if (fs::exists(state) && !fs::is_directory(state))
                return std::unexpected("library cache directory must be a real directory");
        }
        const auto bytes = encode(entries(sight));
        const auto next = luban::sha256::hex(bytes);
        if (present && next == previous) return true;
        fs::create_directories(record.parent_path());
        // A write-ahead ownership record recognises either side of a crash
        // during publication, without adopting a regular file the user wrote.
        const nlohmann::json ownership{{"format", 1}, {"previous", previous}, {"next", next}};
        luban::platform::write_file_atomic(record.string(), ownership.dump() + "\n");
        luban::platform::write_file_atomic(cache.string(), bytes);
        return true;
    } catch (const std::exception& error) {
        return std::unexpected("cannot write the root's library cache: " + std::string(error.what()));
    }
}

std::expected<std::optional<std::string>, std::string> of_view(const fs::path& root, const fs::path& usr, std::span<const Binding> bindings) {
    try {
        Sight sight(root, usr, bindings);
        if (!sight.real("/usr/bin/ldconfig")) return std::optional<std::string>{};
        return std::optional{encode(entries(sight))};
    } catch (const std::exception& error) {
        return std::unexpected("cannot make the library cache of a view: " + std::string(error.what()));
    }
}

std::expected<void, std::string> lead_to_view(const fs::path& etc) {
    const auto at = etc / "ld.so.cache", to = fs::path("/") / kInView, beside = etc / ".xlings-ld.so.cache";
    std::error_code ec;
    const auto status = fs::symlink_status(at, ec);
    if (fs::is_symlink(status) && luban::platform::read_symlink(at, ec) == to && !ec) return {};
    if (fs::exists(status) && !fs::is_symlink(status) && !fs::is_regular_file(status))
        return std::unexpected(at.string() + " is no file; it is left alone");
    fs::remove(beside, ec);
    fs::create_symlink(to, beside, ec);
    if (!ec) fs::rename(beside, at, ec);
    if (!ec) return {};
    const auto why = ec.message();
    fs::remove(beside, ec);
    return std::unexpected(std::format("{}: cannot be led to the view's: {}", at.string(), why));
}

}  // namespace luban::subos::library_cache
