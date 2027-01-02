module luban.subos.caps;

import std;
import luban.platform;
import luban.subos.confine;
import luban.subos.home_view;
import luban.subos.ports;
import luban.subos.tools;
import luban.subos.door;
import nlohmann.json;
import luban.journal;

namespace luban::subos::caps {

std::string_view platform_name() {
    if (luban::platform::on_windows()) return "windows";
    if (luban::platform::on_macos()) return "macos";
    return "linux";
}

Backend backend_of(const tools::Found& f, bool usable = false) {
    return Backend{ .name = f.tool, .bin = f.bin, .source = std::string(tools::to_string(f.source)),
                    .usable = usable };
}

std::optional<Backend> payload_bwrap(const luban::subos::HomeView& home) {
    for (const auto& f : luban::subos::door::tool("bwrap", home, luban::subos::Ports{}))
        if (f.source == tools::Source::Payload) return backend_of(f);
    return std::nullopt;
}

namespace {

std::string read_line(const char* path) {
    std::ifstream in(path);
    std::string v;
    std::getline(in, v);
    return v;
}

// What a probe result depends on: this boot of this kernel (a sysctl or an
// AppArmor profile can change, a reboot resets both), and the binary itself
// -- its bytes, and its owner and mode: dropping a setuid bit or handing the
// file to root changes what it can do and not its mtime.
std::optional<std::string> probe_context() {
    std::error_code ec;
    const auto userns = luban::platform::read_symlink("/proc/self/ns/user", ec);
    if (ec) return std::nullopt;
    const auto mountns = luban::platform::read_symlink("/proc/self/ns/mnt", ec);
    if (ec) return std::nullopt;
    std::ifstream status("/proc/self/status");
    if (!status) return std::nullopt;
    std::string credentials, line;
    while (std::getline(status, line))
        if (line.starts_with("Uid:") || line.starts_with("Gid:") || line.starts_with("CapEff:") ||
            line.starts_with("NoNewPrivs:") || line.starts_with("Seccomp:") ||
            line.starts_with("Seccomp_filters:")) credentials += line + '|';
    if (status.bad() || credentials.empty()) return std::nullopt;
    return userns.string() + '|' + mountns.string() + '|' + credentials;
}

std::string cache_key(const Backend& b, std::string_view context) {
    std::error_code ec;
    auto size = fs::file_size(b.bin, ec);
    auto mtime = fs::last_write_time(b.bin, ec).time_since_epoch().count();
    const auto own = luban::platform::file_ownership(b.bin).value_or(luban::platform::FileOwnership{});
    const unsigned mode = own.mode, uid = own.uid;
    return std::format("userns-v3|{}|{}|{}|{:o}|{}|{}|{}|{}|{}", b.bin.string(), size, mtime, mode, uid,
                       read_line("/proc/sys/kernel/osrelease"),
                       read_line("/proc/sys/kernel/random/boot_id"),
                       read_line("/proc/sys/kernel/apparmor_restrict_unprivileged_userns"), context);
}

nlohmann::json entry_of(const Backend& b) {
    return {{"usable", b.usable}, {"output", b.probe_output}, {"disable_userns_fails", b.disable_userns_fails},
            {"overlay", b.overlay}};
}

nlohmann::json kept_in(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return nlohmann::json::object();
    std::ifstream in(file);
    auto cache = nlohmann::json::parse(in, nullptr, false);
    return cache.is_object() ? cache : nlohmann::json::object();
}

void keep_in(const fs::path& file, const nlohmann::json& cache) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    auto tmp = fs::path(file.string() + ".tmp");
    std::ofstream(tmp) << cache.dump();
    fs::rename(tmp, file, ec);
}

// state/isolation-caps.json (design §18): probe results per key. A probe
// is a process start per candidate per entry; on the hot path it is not.
void probe_cached(std::vector<Backend>& all, const luban::subos::HomeView& home, bool fresh) {
    // Host and producer have different namespace/credential authority, even
    // when their backend bytes match. An unobserved context is never cached.
    const auto context = probe_context();
    if (!context) {
        for (auto& backend : all) probe_bwrap(backend);
        return;
    }
    const auto file = home.caps_cache();
    auto cache = fresh ? nlohmann::json::object() : kept_in(file);
    bool dirty = false;
    for (auto& b : all) {
        const auto key = cache_key(b, *context);
        // An entry from before a fact was probed is probed again.
        if (auto it = cache.find(key); it != cache.end() && it->is_object() && it->contains("overlay")) {
            b.usable = it->value("usable", false);
            b.probe_output = it->value("output", "");
            b.disable_userns_fails = it->value("disable_userns_fails", "");
            b.overlay = it->value("overlay", false);
            luban::journal::trace("caps", std::format("{}: cached ({})", b.bin.string(), b.usable ? "usable" : "fails"));
            continue;
        }
        probe_bwrap(b);
        luban::journal::trace("caps", std::format("{}: probed ({})", b.bin.string(), b.usable ? "usable" : "fails"));
        cache[key] = entry_of(b);
        dirty = true;
    }
    if (!dirty) return;
    // Bounded: entries for binaries and boots long gone are not worth keeping.
    if (cache.size() > 32) cache = nlohmann::json::object();
    for (auto& b : all) cache[cache_key(b, *context)] = entry_of(b);
    keep_in(file, cache);
}

// Which file it is: a later version at the same place is asked anew.
std::string told_by(const fs::path& file) {
    std::error_code ec;
    return std::format("{}|{}|{}", file.string(), fs::file_size(file, ec), fs::last_write_time(file, ec).time_since_epoch().count());
}

// The first numbers of a version: a kernel's release, a package's directory.
using Numbers = std::array<int, 3>;
std::optional<Numbers> numbers_of(std::string_view text) {
    Numbers out{};
    for (std::size_t at = 0; auto& number : out) {
        const auto [end, error] = std::from_chars(text.data() + at, text.data() + text.size(), number);
        if (error != std::errc{}) return at == 0 ? std::nullopt : std::optional(out);
        at = static_cast<std::size_t>(end - text.data());
        if (at == text.size() || text[at] != '.') break;
        ++at;
    }
    return out;
}

// okrun gives a start its names since 0.10.10, and the kernel holds a program to them without a name space since 6.2.
constexpr Numbers kRunnerGivesNames{0, 10, 10}, kKernelHolds{6, 2, 0};

}  // namespace

Holding holding(const luban::subos::HomeView& home, const luban::subos::Ports& ports, bool fresh) {
    Holding out{.missing = luban::subos::confine::cannot_hold()};
    if (out.missing.empty() || !luban::platform::on_linux() || !ports.own_image) return out;
    const auto image = ports.own_image();
    if (!image) return out;
    const auto kernel = numbers_of(read_line("/proc/sys/kernel/osrelease"));
    if (!kernel || *kernel < kKernelHolds) return out;
    const auto runner = luban::subos::door::first_tool("okrun", home, ports);
    if (!runner) {
        out.fix = "xlings install okrun";
        return out;
    }
    // A payload lies at <version>/bin/okrun.
    if (const auto version = numbers_of(runner->bin.parent_path().parent_path().filename().string()); version && *version < kRunnerGivesNames) {
        out.fix = "xlings update okrun";
        return out;
    }
    std::vector<std::string> through{runner->bin.string(), "--argv0=xlings", "--", image->string()};
    const auto context = probe_context();
    const auto key = std::format("held-v1|{}|{}|{}|{}|{}", told_by(runner->bin), told_by(*image), read_line("/proc/sys/kernel/osrelease"),
                                 read_line("/proc/sys/kernel/random/boot_id"), context.value_or(""));
    auto cache = context && !fresh ? kept_in(home.caps_cache()) : nlohmann::json::object();
    std::string said;
    if (const auto it = cache.find(key); it != cache.end() && it->is_string()) {
        said = it->get<std::string>();
    } else {
        auto words = through;
        words.emplace_back(luban::subos::confine::kHeldWord);
        std::string command;
        for (const auto& word : words) command += luban::platform::shell_quote(word) + " ";
        auto [status, output] = luban::platform::run_command_capture(command);
        output.erase(output.find_last_not_of('\n') + 1);
        said = status == 0 ? std::string{} : output.empty() ? std::format("{} ended with {}", runner->bin.string(), status) : output;
        if (context) {
            auto all = kept_in(home.caps_cache());
            if (all.size() > 32) all = nlohmann::json::object();
            all[key] = said;
            keep_in(home.caps_cache(), all);
        }
    }
    if (said.empty()) return {.missing = {}, .fix = {}, .through = std::move(through)};
    out.missing = said;
    return out;
}

std::vector<Backend> bwrap_candidates(const luban::subos::HomeView& home, const luban::subos::Ports& ports, bool fresh) {
    std::vector<Backend> out;
    if (!luban::platform::on_linux()) return out;
    for (const auto& f : luban::subos::door::tool("bwrap", home, ports)) out.push_back(backend_of(f));
    probe_cached(out, home, fresh);
    return out;
}

std::optional<Backend> locate_bwrap(const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    auto all = bwrap_candidates(home, ports);
    // In the table's order, the one that can do the most: forbid nested user
    // namespaces, then overlays.
    for (auto& b : all) if (b.usable && b.disable_userns_fails.empty() && b.overlay) return b;
    for (auto& b : all) if (b.usable && b.disable_userns_fails.empty()) return b;
    for (auto& b : all) if (b.usable && b.overlay) return b;
    for (auto& b : all) if (b.usable) return b;
    if (!all.empty()) return all.front();
    return std::nullopt;
}

std::optional<fs::path> locate_pasta(const luban::subos::HomeView& home, const luban::subos::Ports& ports, std::string& why_not) {
    auto found = luban::subos::door::first_tool("pasta", home, ports);
    if (!found) {
        why_not = "pasta (passt) is not installed";
        return std::nullopt;
    }
    std::error_code ec;
    if (!fs::exists("/dev/net/tun", ec)) {
        why_not = "/dev/net/tun is missing on this host";
        return std::nullopt;
    }
    return found->bin;
}

void probe_bwrap(Backend& b) {
    auto cmd = luban::platform::shell_quote(b.bin.string()) + " --unshare-user --ro-bind / / -- /bin/true";
    auto [status, output] = luban::platform::run_command_capture(cmd);
    b.usable = status == 0;
    b.probe_output = b.usable ? std::string{} : std::move(output);
    b.disable_userns_fails.clear();
    b.overlay = false;
    if (!b.usable) return;
    const auto help = luban::platform::run_command_capture(luban::platform::shell_quote(b.bin.string()) + " --help").second;
    // A setuid bwrap refuses overlays ("not permitted in setuid mode").
    std::error_code ec;
    const bool setuid = (fs::status(b.bin, ec).permissions() & fs::perms::set_uid) != fs::perms::none;
    b.overlay = !setuid && help.find("--overlay-src") != std::string::npos;
    auto [locked, why] = luban::platform::run_command_capture(
        luban::platform::shell_quote(b.bin.string()) + " --unshare-user --disable-userns --ro-bind / / -- /bin/true");
    if (locked != 0) {
        b.disable_userns_fails = why.substr(0, why.find('\n'));
        if (b.disable_userns_fails.empty()) b.disable_userns_fails = std::format("exit {}", locked);
    }
}

Caps probe(const luban::subos::HomeView& home, const luban::subos::Ports& ports) {
    Caps c;
    c.platform = std::string(platform_name());
    auto held = holding(home, ports);
    c.openkal = held.missing.empty();
    c.openkal_missing = std::move(held.missing);
    c.openkal_fix = std::move(held.fix);
    c.openkal_through = std::move(held.through);
    if (luban::platform::on_linux()) {
        c.bwrap = locate_bwrap(home, ports);
        c.userns = c.bwrap && c.bwrap->usable;
        c.pasta = locate_pasta(home, ports, c.pasta_missing);
        c.seccomp = true;
        c.kernel = luban::platform::kernel_release();
    }
    return c;
}

}  // namespace luban::subos::caps
