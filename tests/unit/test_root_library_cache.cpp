import luban.testkit;
import std;
import luban.subos.library_cache;
import luban.subos.caps;
import luban.platform.root_mount;
import luban.okelf;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace lc = luban::subos::library_cache;
namespace fs = std::filesystem;

namespace {

// A shared library as small as a loader's table needs it: its header, one segment, and a dynamic
// section that states its name. Little-endian, 64 bits.
void library(const fs::path& file, std::string_view soname, std::uint16_t machine = 62) {
    std::string out;
    const auto put = [&]<typename T>(T value) {
        for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<char>(static_cast<unsigned char>(value >> (8 * i))));
    };
    constexpr std::uint64_t kDynamic = 64 + 2 * 56, kStrings = kDynamic + 4 * 16;
    const std::uint64_t size = kStrings + soname.size() + 2;
    out = std::string("\x7f" "ELF\x02\x01\x01", 7) + std::string(9, '\0');
    put(std::uint16_t{3}); put(machine); put(std::uint32_t{1});
    put(std::uint64_t{0}); put(std::uint64_t{64}); put(std::uint64_t{0});
    put(std::uint32_t{0}); put(std::uint16_t{64}); put(std::uint16_t{56}); put(std::uint16_t{2});
    put(std::uint16_t{64}); put(std::uint16_t{0}); put(std::uint16_t{0});
    const auto segment = [&](std::uint32_t type, std::uint64_t offset, std::uint64_t length) {
        put(type); put(std::uint32_t{4});
        for (const auto value : {offset, offset, offset, length, length, std::uint64_t{8}}) put(value);
    };
    segment(1, 0, size);
    segment(2, kDynamic, 4 * 16);
    const std::uint64_t name = soname.empty() ? 0x6ffffef5 : 14;   // without a name: another tag in its place
    for (const auto& [tag, value] : {std::pair{name, std::uint64_t{1}}, {5, kStrings}, {10, soname.size() + 2}, {0, 0}}) {
        put(static_cast<std::uint64_t>(tag)); put(static_cast<std::uint64_t>(value));
    }
    out.push_back('\0');
    out.append(soname).push_back('\0');
    tk::write_file(file, out);
}

// A cache file read as its loader reads it: whole, or an empty answer.
std::vector<lc::Entry> decode(const std::string& bytes) {
    const auto get = [&]<typename T>(T, std::size_t at) {
        T value{};
        for (std::size_t i = 0; i < sizeof(T) && at + i < bytes.size(); ++i)
            value |= static_cast<T>(static_cast<T>(static_cast<unsigned char>(bytes[at + i])) << (8 * i));
        return value;
    };
    const auto word = [&](std::size_t at) { return get(std::uint32_t{}, at); };
    const auto text = [&](std::size_t at) { return at < bytes.size() ? std::string(bytes.c_str() + at) : std::string{}; };
    if (!bytes.starts_with("glibc-ld.so.cache1.1") || (bytes[28] & 3) != 2) return {};
    std::vector<std::string> variants;
    if (const auto extensions = word(32); extensions != 0 && word(extensions) == 0xeaa42174)
        for (std::uint32_t i = 0; i < word(extensions + 4); ++i) {
            const auto section = extensions + 8 + 16 * i;
            if (word(section) != 1) continue;
            for (std::uint32_t k = 0; k < word(section + 12); k += 4) variants.push_back(text(word(word(section + 8) + k)));
        }
    std::vector<lc::Entry> out;
    for (std::uint32_t i = 0; i < word(20); ++i) {
        const std::size_t at = 48 + 24 * i;
        const auto hwcap = get(std::uint64_t{}, at + 16);
        const bool variant = (hwcap >> 62) == 1 && (hwcap & 0xffffffff) < variants.size();
        out.push_back({text(word(at + 4)), text(word(at + 8)), word(at), variant ? variants[hwcap & 0xffffffff] : std::string{}});
    }
    return out;
}

// A root of a home: /usr is a generation apart from its tree, and the generation is links into the
// store, which the root sees where its view binds it.
struct Root {
    tk::Home home = tk::Home::isolated("library-cache");
    fs::path tree = home.root() / "machine";
    fs::path usr = home.root() / "generation/usr";
    fs::path store = home.root() / "store";
    std::vector<luban::platform::root_mount::Binding> bindings{{store, "/xlings/store"}};

    Root() {
        fs::create_directories(tree / "etc");
        tk::write_file(usr / "bin/ldconfig", "never started");
    }
    void link(const std::string& name, const std::string& package) const {
        fs::create_directories((usr / name).parent_path());
        fs::create_symlink("/xlings/store/" + package, usr / name);
    }
    std::string cache() const { return tk::read_file(tree / "etc/ld.so.cache"); }
};

}  // namespace

UTest RootLibraryCache__IsWrittenFromTheContentAloneAndStartsNothing{"RootLibraryCache.IsWrittenFromTheContentAloneAndStartsNothing", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    if constexpr (tk::is_windows) skip("a root's tree is links, which this system gives an administrator");
    Root root;
    library(root.store / "z/libz.so.1.3", "libz.so.1");
    library(root.store / "z/libz.so.1.2", "libz.so.1");
    library(root.store / "z/v3/libz.so.1", "libz.so.1");
    library(root.store / "z/arm/libz.so.1", "libz.so.1", 183);
    library(root.store / "plain/libplain.so", "");
    library(root.store / "local/liblocal.so.2", "liblocal.so.2");
    tk::write_file(root.store / "z/script.so", "INPUT(libz.so.1)");
    root.link("lib/libz.so.1.3", "z/libz.so.1.3");
    root.link("lib/libz.so.1.2", "z/libz.so.1.2");
    root.link("lib/libz.so.1", "z/libz.so.1.3");
    root.link("lib/libz.so", "z/libz.so.1.3");                       // what dlopen("libz.so") and a linker ask for
    root.link("lib/glibc-hwcaps/x86-64-v3/libz.so.1", "z/v3/libz.so.1");
    root.link("lib/libplain.so", "plain/libplain.so");
    root.link("lib/libscript.so", "z/script.so");                    // a linker's script, no library
    root.link("lib/libgone.so.1", "gone/libgone.so.1");              // leads nowhere
    root.link("lib/notes.so.txt", "z/libz.so.1.3");                  // no library's name
    fs::create_symlink("lib", root.usr / "lib64");                   // one directory by two names
    fs::create_directories(root.tree / "opt");
    fs::create_symlink("/xlings/store/local", root.tree / "opt/lib");
    fs::create_directory_symlink("/xlings/store/z/arm", root.tree / "opt/arm");
    tk::write_file(root.tree / "etc/ld.so.conf", "# where else\ninclude ld.so.conf.d/*.conf\n/opt/absent\n");
    tk::write_file(root.tree / "etc/ld.so.conf.d/a.conf", "/opt/lib/   # a package's\r\n/opt/arm\n");
    tk::write_file(root.tree / "etc/ld.so.conf.d/b.txt", "/etc\n");

    const auto made = lc::refresh(root.tree, root.usr, root.bindings);
    expect(fatal(made.has_value())) << made.error();
    expect(*made);
    const std::vector<lc::Entry> expected{
        {"libz.so.1", "/opt/arm/libz.so.1", 0x0a03, ""},
        {"libz.so.1", "/usr/lib/glibc-hwcaps/x86-64-v3/libz.so.1", 0x0303, "x86-64-v3"},
        {"libz.so.1", "/usr/lib/libz.so.1", 0x0303, ""},
        {"libz.so", "/usr/lib/libz.so", 0x0303, ""},
        {"libplain.so", "/usr/lib/libplain.so", 0x0303, ""},
        {"liblocal.so.2", "/opt/lib/liblocal.so.2", 0x0303, ""},
    };
    const auto bytes = root.cache();
    const auto found = decode(bytes);
    expect(found == expected) << [&] {
        std::string said;
        for (const auto& e : found) said += std::format("{} {} {:#x} {}\n", e.name, e.path, e.flags, e.hwcaps);
        return said;
    }();

    // Asked again, the same file and no write; after a change of the content, the content's.
    const auto written = fs::last_write_time(root.tree / "etc/ld.so.cache");
    expect(lc::refresh(root.tree, root.usr, root.bindings).has_value());
    expect(fs::last_write_time(root.tree / "etc/ld.so.cache") == written) << "nothing changed, and it was written again";
    fs::remove(root.usr / "lib/libz.so.1");
    expect(lc::refresh(root.tree, root.usr, root.bindings).has_value());
    const auto after = decode(root.cache());
    const auto z = std::ranges::find_if(after, [](const lc::Entry& e) { return e.name == "libz.so.1" && e.path.starts_with("/usr/lib/libz"); });
    expect(fatal(z != after.end()));
    expect(eq(z->path, std::string("/usr/lib/libz.so.1.3"))) << "without a file of the name, the highest version that has it";

    // The running machine's: its /usr is read as the generation it is, mounted or not.
    root.usr = root.home.root() / "generation/usr";
    lc::Sight sight(root.tree, root.usr, root.bindings);
    expect(sight.real("/usr/lib64/libz.so.1.3") == std::optional<fs::path>("/xlings/store/z/libz.so.1.3"));
    expect(!sight.real("/usr/lib/libgone.so.1").has_value());
}};

UTest RootLibraryCache__HasWhatLdconfigFindsOnThisMachineAndItsLoaderTakesIt{"RootLibraryCache.HasWhatLdconfigFindsOnThisMachineAndItsLoaderTakesIt", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    if constexpr (!tk::is_linux) skip("glibc's ldconfig, which is Linux's");
    fs::path ldconfig;
    for (const auto* path : {"/usr/sbin/ldconfig.real", "/sbin/ldconfig.real", "/usr/sbin/ldconfig", "/sbin/ldconfig"})
        if (std::error_code ec; ldconfig.empty() && fs::exists(path, ec) && luban::okelf::is_elf(path)) ldconfig = path;
    if (ldconfig.empty()) skip("this machine has no ldconfig");
    auto home = tk::Home::isolated("library-cache-parity");
    const auto theirs = home.root() / "theirs.cache", ours = home.root() / "ours.cache";
    // This machine's libraries as those of a root whose configuration names every directory of
    // them: which ones a distribution's ldconfig knows without being told is its own.
    const auto conf = home.root() / "machine/etc/ld.so.conf";
    std::vector<luban::platform::root_mount::Binding> bindings{{"/etc/alternatives", "/etc/alternatives"}};
    std::string directories;
    for (const fs::path top : {"/usr/lib", "/lib", "/lib64"}) {
        bindings.push_back({top, top});
        directories += top.string() + "\n";
        std::error_code ec;
        for (fs::directory_iterator it(top, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().filename().string().ends_with("-linux-gnu")) directories += it->path().string() + "\n";
    }
    tk::write_file(conf, directories);
    const auto ran = tk::run({.argv = {ldconfig.string(), "-X", "-i", "-C", theirs.string(), "-f", conf.string(), "/usr/lib", "/usr/lib64"},
                              .env = home.env()});
    if (!fs::exists(theirs)) skip("ldconfig wrote no cache here: " + ran.transcript());

    // By name, processor and variant: which file a loader gets. ldconfig writes an entry also where
    // no file has the name it states; its own dynamic linker's directories are read by it alone.
    using Key = std::tuple<std::string, std::uint32_t, std::string>;
    const auto chosen = [](const std::vector<lc::Entry>& entries) {
        std::map<Key, fs::path> out;
        for (const auto& e : entries) {
            std::error_code ec;
            const auto file = fs::canonical(e.path, ec);
            if (!ec) out.try_emplace(Key{e.name, e.flags, e.hwcaps}, file);
        }
        return out;
    };
    lc::Sight sight(home.root() / "machine", "/usr", bindings);
    const auto entries = lc::entries(sight);
    const auto wanted = chosen(decode(tk::read_file(theirs))), got = chosen(entries);
    expect(gt(wanted.size(), std::size_t{0}));
    for (const auto& [key, file] : wanted) {
        const auto at = got.find(key);
        expect(at != got.end() && at->second == file)
            << std::get<0>(key) << " is " << file.string() << " for ldconfig and " << (at == got.end() ? "absent" : at->second.string());
    }

    // Our file, read by glibc's own programs: ldconfig lists as many, and the loader finds the
    // libraries of a program in it without looking through a directory.
    tk::write_file(ours, lc::encode(entries));
    const auto listed = tk::run({.argv = {ldconfig.string(), "-p", "-C", ours.string()}, .env = home.env()});
    expect(listed.out.starts_with(std::format("{} libs found in cache", entries.size()))) << listed.transcript().substr(0, 400);
    if (const auto why = tk::probe("bwrap")) skip("the loader itself was not asked: " + *why);
    const auto bwrap = luban::subos::caps::probe({home.dir()}, {});
    if (!bwrap.bwrap || !bwrap.bwrap->usable) skip("the loader itself was not asked: bwrap cannot start here");
    auto env = home.env();
    env["LD_DEBUG"] = "libs";
    const auto started = tk::run({.argv = {bwrap.bwrap->bin.string(), "--ro-bind", "/", "/", "--tmpfs", "/etc",
                                           "--ro-bind", ours.string(), "/etc/ld.so.cache", "--",
                                           "/bin/sh", "-c", "exec /bin/ls /"}, .env = env});
    expect(eq(started.exit_code, 0)) << started.transcript().substr(0, 2000);
    expect(started.transcript().contains("search cache=/etc/ld.so.cache")) << started.transcript().substr(0, 2000);
}};

UTest RootLibraryCache__ARootWithoutGlibcAndAnUnknownCacheAreLeftAsTheyAre{"RootLibraryCache.ARootWithoutGlibcAndAnUnknownCacheAreLeftAsTheyAre", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    auto home = tk::Home::isolated("library-cache");
    const auto root = home.root() / "root";
    tk::write_file(root / "etc/ld.so.cache", "user-owned bytes");
    auto missing = lc::refresh(root, root / "usr");
    expect(fatal(static_cast<bool>(missing.has_value()))) << missing.error();
    expect(!static_cast<bool>(*missing));
    tk::write_file(root / "usr/bin/ldconfig", "never started");
    auto malformed = lc::refresh(root, root / "usr");
    expect(fatal(!static_cast<bool>(malformed.has_value())));
    expect(ne(malformed.error().find("unknown format"), std::string::npos));
    expect(eq(tk::read_file(root / "etc/ld.so.cache"), "user-owned bytes"));
}};

UTest RootLibraryCache__ARecognisableCacheStillNeedsProofThatXlingsOwnsIt{"RootLibraryCache.ARecognisableCacheStillNeedsProofThatXlingsOwnsIt", tag{"area:subos"}, clause{"ROOT-LDCACHE"}, [] {
    auto home = tk::Home::isolated("unowned-library-cache");
    const auto root = home.root() / "root";
    const auto bytes = std::string("glibc-ld.so.cache1.1") + std::string(64, '\0');
    tk::write_file(root / "etc/ld.so.cache", bytes);
    tk::write_file(root / "usr/bin/ldconfig", "never started");
    const auto result = lc::refresh(root, root / "usr");
    expect(fatal(!static_cast<bool>(result.has_value())));
    expect(ne(result.error().find("ownership record"), std::string::npos));
    expect(eq(tk::read_file(root / "etc/ld.so.cache"), bytes));
    expect(!static_cast<bool>(std::filesystem::exists(root / "etc/xlings/ldcache.json")));
}};
