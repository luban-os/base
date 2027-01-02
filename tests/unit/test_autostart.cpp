// A program started for a person (luban.autostart): the entry of each system, made, read and removed on any.
import std;
import luban.autostart;
import luban.platform;
import luban.testkit;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
namespace tk = luban::testkit;
namespace start = luban::autostart;
using Kind = start::System::Kind;
using When = start::When;
using Words = std::vector<std::string>;

namespace {

// A program by a whole path on the system this runs on, and arguments that each language of an entry has to quote.
const std::string kProgram = (fs::temp_directory_path() / "a place/bin/program").string();
const Words kHard{kProgram, "subos", "", "two words", "a \"quoted\" one", "back\\slash\\", "100% $HOME", "<&>", "--x--", "é中"};

start::System of(Kind kind, const fs::path& root) {
    return {.kind = kind, .entries = root / "entries", .lingering = root / "linger/me", .missing = kind == Kind::None ? "systemd does not run here" : ""};
}

}  // namespace

UTest Autostart__AnEntryIsReadAsItWasMadeOnEverySystem{"Autostart.AnEntryIsReadAsItWasMadeOnEverySystem", tag{"area:platform"}, clause{"AUTOSTART-FILES"}, [] {
    const auto home = tk::Home::isolated("autostart");
    for (const auto& [kind, name] : {std::pair{Kind::Systemd, "xlings-1.service"}, {Kind::Launchd, "xlings-1.plist"}, {Kind::StartupFolder, "xlings-1.cmd"}}) {
        const auto system = of(kind, home.root() / name);
        start::Entry entry{.name = "xlings-1", .title = "SubOSes of 50%", .command = kHard, .when = When::Login};
        expect(!start::find(system, "xlings-1"));
        const auto added = start::add(system, entry);
        expect(fatal(added.has_value())) << name << ": " << (added ? "" : added.error().why);
        expect(eq(added->file.filename().string(), name) && added->then.empty());
        const auto found = start::find(system, "xlings-1");
        expect(fatal(found.has_value())) << tk::read_file(added->file);
        expect(found->entry == entry) << tk::read_file(added->file);
        expect(eq(found->not_yet, ""));
        // cmd reads a variable in the line of the mark too, and XML the end of a comment.
        const auto text = tk::read_file(added->file);
        const auto mark = text.substr(text.find("luban.autostart: "), text.find('\n', text.find("luban.autostart: ")) - text.find("luban.autostart: "));
        expect(!mark.contains('%') && (kind != Kind::Launchd || mark.find("--") == mark.find("-->"))) << mark;
        // Again, for a program that lies elsewhere now: one entry, the later.
        entry.command = {kProgram + "-2"};
        expect(start::add(system, entry).has_value() && start::find(system, "xlings-1")->entry == entry);
        expect(start::remove(system, "xlings-1").value_or(false) && !start::find(system, "xlings-1") && !fs::exists(added->file));
        expect(!start::remove(system, "xlings-1").value_or(true));
        // What is somebody's own is left as it is.
        tk::write_file(added->file, "somebody's own\n");
        expect(!start::add(system, entry) && !start::remove(system, "xlings-1").value_or(true) && eq(tk::read_file(added->file), "somebody's own\n"));
    }
}};

UTest Autostart__BeforeALoginOnlyWhereThePersonCanHaveIt{"Autostart.BeforeALoginOnlyWhereThePersonCanHaveIt", tag{"area:platform"}, clause{"AUTOSTART-REFUSED"}, [] {
    const auto home = tk::Home::isolated("autostart-boot");
    start::Entry entry{.name = "x", .title = "x", .command = {kProgram}, .when = When::Boot};
    const auto systemd = of(Kind::Systemd, home.root() / "s");
    const auto added = start::add(systemd, entry);
    expect(fatal(added.has_value()));
    expect(eq(added->then, Words{"loginctl", "enable-linger"}));
    expect(start::find(systemd, "x")->not_yet.contains("enable-linger"));
    tk::write_file(systemd.lingering, "");
    expect(start::add(systemd, entry)->then.empty() && start::find(systemd, "x")->not_yet.empty());
    // Where it is not known whether they do, it is asked for and nothing is claimed.
    auto unknown = systemd;
    unknown.lingering.clear();
    expect(eq(start::add(unknown, entry)->then, Words{"loginctl", "enable-linger"}) && start::find(unknown, "x")->not_yet.empty());
    // Switched off by a person's `systemctl --user disable`.
    fs::remove(systemd.entries / "default.target.wants/x.service");
    expect(start::find(systemd, "x")->not_yet.contains("disabled"));
    for (const auto kind : {Kind::Launchd, Kind::StartupFolder}) {
        const auto refused = start::add(of(kind, home.root() / "o"), entry);
        expect(!refused && refused.error().why.contains("administrator")) << (refused ? "" : refused.error().why);
        expect(!fs::exists(home.root() / "o"));
    }
    const auto none = start::add(of(Kind::None, home.root() / "n"), entry);
    expect(!none && none.error().instead.contains("@reboot") && none.error().instead.contains("program"));
    for (const auto* name : {"", "a/b", "..", ".x", "a b"}) expect(!start::add(systemd, {.name = name, .title = "", .command = {kProgram}})) << name;
    expect(!start::add(systemd, {.name = "y", .title = "", .command = {"program"}})) << "a path that depends on where it is read";
}};

// The system's own reader of a unit, where there is one: what it starts is what was asked.
UTest Autostart__SystemdReadsTheCommandAsItWasStated{"Autostart.SystemdReadsTheCommandAsItWasStated", tag{"area:platform"}, clause{"AUTOSTART-FILES"}, only{platform::linux}, [] {
    const fs::path verify = "/usr/bin/systemd-analyze";
    if (!fs::exists(verify)) skip("no systemd-analyze here");
    const auto home = tk::Home::isolated("autostart-unit");
    const auto system = of(Kind::Systemd, home.root());
    auto words = kHard;
    words.front() = "/bin/true";
    const auto added = start::add(system, {.name = "unit", .title = "t", .command = words});
    expect(fatal(added.has_value()));
    const auto said = tk::run({.argv = {verify.string(), "verify", "--user", "--man=no", added->file.string()}, .env = {{"XDG_RUNTIME_DIR", home.root().string()}, {"HOME", home.root().string()}, {"PATH", "/usr/bin:/bin"}}});
    expect(!said.transcript().contains("unit.service:")) << said.transcript() << tk::read_file(added->file);
}};
