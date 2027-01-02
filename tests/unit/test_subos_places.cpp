// A sandbox held by openkal itself (design 2026-12-30-host-independence D312): its mounts said as directories, and a
// program started within them that finds nothing else. No bwrap takes part.
import luban.testkit;
import std;
import luban.okelf;
import luban.subos.backend;
import luban.subos.boundary;
import luban.subos.caps;
import luban.subos.confine;
import luban.subos.home_view;
import luban.subos.network;
import luban.subos.places;
import luban.subos.policy;
import luban.subos.spec;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace sp = luban::subos::spec;
namespace confine = luban::subos::confine;
namespace places = luban::subos::places;
using sp::MountKind;

namespace {

// The confined program: this one again. It says what it finds of each path it was given, one line a question.
child held_child{"held", [](std::vector<std::string> args) {
    auto arrived = confine::arrive();
    if (!arrived) { std::println(std::cerr, "{}", arrived.error()); return 3; }
    std::string found;
    for (const auto& question : args) {
        const fs::path path = question.substr(2);
        std::error_code ec;
        std::string answer;
        if (question.starts_with("r:")) answer = fs::is_regular_file(path, ec) ? tk::read_file(path) : "-";
        else if (question.starts_with("w:")) answer = (std::ofstream(path) << "written").flush() ? "yes" : "no";
        else answer = std::to_string(std::ranges::distance(fs::directory_iterator("/proc", ec), fs::directory_iterator()) > 0
                                         ? std::ranges::count_if(fs::directory_iterator("/proc", ec), [](const auto& e) {
                                               return std::ranges::all_of(e.path().filename().string(), [](char c) { return c >= '0' && c <= '9'; }); })
                                         : 0);
        found += std::format("{}={}\n", question, answer);
    }
    return arrived->channel.send(found) ? 0 : 4;
}};

// What this program needs to start where nothing but what is given is found.
void with_itself(std::vector<sp::MountOp>& mounts) {
    for (const auto* top : {"/usr", "/bin", "/lib", "/lib64"})
        if (fs::is_directory(top)) mounts.push_back({MountKind::RoBind, fs::canonical(top).string(), top});
    std::set<fs::path> own;
    for (const auto& part : self_command()) own.insert(fs::path(part).parent_path());
    if (const auto elf = luban::okelf::read(self_command().front())) {
        for (const auto& directory : elf->searchPaths) own.insert(directory);
        if (!elf->interpreter.empty()) own.insert(fs::path(elf->interpreter).parent_path());
    }
    for (const auto& directory : own)
        if (directory.is_absolute() && fs::is_directory(directory) && !directory.string().starts_with("/usr") && !directory.string().starts_with("/lib"))
            mounts.push_back({MountKind::RoBind, directory.string(), directory.string()});
}

std::map<std::string, std::string> answers(confine::Started& started) {
    std::map<std::string, std::string> out;
    auto message = started.channel().receive();
    if (!message) return out;
    std::istringstream lines(message->bytes);
    for (std::string line; std::getline(lines, line);) out[line.substr(0, line.find('='))] = line.substr(line.find('=') + 1);
    return out;
}

const places::Place* at(const std::vector<places::Place>& all, std::string_view path) {
    const auto it = std::ranges::find(all, path, &places::Place::at);
    return it == all.end() ? nullptr : &*it;
}

}  // namespace

UTest SubosPlaces__MountsAreSaidAsDirectories{"SubosPlaces.MountsAreSaidAsDirectories", tag{"area:subos"}, clause{"SUBOS-HELD-BY-OPENKAL"}, only{mcpplibs::mtest::platform::linux}, [] {
    const auto home = tk::Home::isolated("places");
    const auto host = home.root() / "host", own = home.root() / "own", identity = home.root() / "identity";
    tk::write_file(host / "store/bin/tool", "tool");
    tk::write_file(host / "resolv.conf", "nameserver 9.9.9.9\n");
    tk::write_file(identity / "passwd", "me");
    fs::create_directories(own);
    const std::vector<sp::MountOp> mounts{
        {MountKind::Dev, "", "/dev"},
        {MountKind::Proc, "", "/proc"},
        {MountKind::RoBind, host.string(), host.string()},
        {MountKind::RoBind, (host / "resolv.conf").string(), "/etc/resolv.conf"},
        {MountKind::Bind, (identity / "passwd").string(), "/etc/passwd"},
        {MountKind::Tmpfs, "", (host / "store").string()},
        {MountKind::Dir, "", "/srv/empty"},
    };
    auto laid = places::lay_out(mounts, own);
    expect(fatal(laid.has_value())) << (laid ? "" : laid.error());
    const auto* root = at(*laid, "/");
    expect(fatal(root != nullptr));
    expect(eq(laid->front().at, "/"));
    expect(!root->write);
    expect(at(*laid, host.string()) && at(*laid, host.string())->from == host && !at(*laid, host.string())->write);
    // Empty, written, and the host's directory by that name hidden.
    const auto* covered = at(*laid, (host / "store").string());
    expect(fatal(covered != nullptr));
    expect(covered->write && covered->from != host / "store" && fs::is_empty(covered->from));
    // A file that is read is there as it was; one that is written is its own directory's.
    expect(eq(tk::read_file(root->from / "etc/resolv.conf"), "nameserver 9.9.9.9\n"));
    expect(fs::is_symlink(root->from / "etc/passwd"));
    const auto given = std::ranges::find(*laid, identity, &places::Place::from);
    expect(fatal(given != laid->end()));
    expect(given->write && fs::read_symlink(root->from / "etc/passwd") == fs::path(given->at) / "passwd");
    expect(fs::is_directory(root->from / "srv/empty") && fs::is_directory(root->from / "proc") && fs::is_directory(root->from / "dev"));

    // What is no directory and cannot be made one is said, with its name.
    const auto refused = [&](std::vector<sp::MountOp> asked) {
        const auto place = own / std::format("refused-{}", asked.front().dst.size());
        fs::create_directories(place);
        auto answer = places::lay_out(asked, place);
        return answer ? std::string("laid out") : answer.error();
    };
    expect(refused({{MountKind::DevBind, "/dev/null", "/dev/dri/card0"}}).contains("/dev/dri/card0"));
    // One that is written though more lies beside it: that file, and nothing of the rest.
    tk::write_file(identity / "secret", "s");
    const auto alone = own / "alone";
    fs::create_directories(alone);
    auto one = places::lay_out(std::vector<sp::MountOp>{{MountKind::Bind, (identity / "passwd").string(), "/etc/passwd"}}, alone);
    expect(fatal(one.has_value())) << (one ? "" : one.error());
    const auto shelf = std::ranges::find_if(*one, [](const places::Place& p) { return p.write; });
    expect(fatal(shelf != one->end()));
    expect(fs::equivalent(shelf->from / "passwd", identity / "passwd") && !fs::exists(shelf->from / "secret"));
    expect(eq(places::named_in(*one, "/etc/passwd"), shelf->at + "/passwd"));
    // Nothing of the host's is touched to make it fit: a file in a directory that is written stays, and is said.
    expect(refused({{MountKind::Bind, identity.string(), "/id/"}, {MountKind::RoBind, (identity / "secret").string(), "/id/secret"}}).contains("cannot be kept from being written"));
    expect(eq(tk::read_file(identity / "secret"), "s"));
    // A file for a name the host's directory does not have is not put there, and leaves nothing.
    expect(refused({{MountKind::Bind, identity.string(), "/id"}, {MountKind::Bind, (host / "a").string(), "/id/new"}}).contains("cannot be put into"));
    expect(!fs::exists(fs::symlink_status(identity / "new")));
    // A directory to mount on is made beneath a written one, and never through a link that lies in it.
    fs::create_directories(home.root() / "elsewhere");
    fs::create_directory_symlink(home.root() / "elsewhere", identity / "planted");
    expect(refused({{MountKind::Bind, identity.string(), "/id"}, {MountKind::Tmpfs, "", "/id/planted/made"}}).contains("is a link"));
    expect(!fs::exists(home.root() / "elsewhere/made"));
    fs::remove(identity / "planted");
    expect(refused({{MountKind::RoBind, host.string(), "/h"}, {MountKind::Tmpfs, "", "/h/nowhere"}}).contains("no directory there to cover"));
}};

UTest SubosPlaces__AProgramHeldByOpenkalFindsItsPlacesAndNothingElse{"SubosPlaces.AProgramHeldByOpenkalFindsItsPlacesAndNothingElse", tag{"area:subos"}, clause{"SUBOS-HELD-BY-OPENKAL"}, [] {
    if (const auto missing = confine::cannot_hold(); !missing.empty()) skip("openkal holds no program here: " + missing);
    const auto home = tk::Home::isolated("held");
    const auto store = home.root() / "store", secret = home.root() / "secret", own = home.root() / "own";
    tk::write_file(store / "tool", "tool");
    tk::write_file(secret, "secret");
    fs::create_directories(own);
    sp::SandboxSpec sandbox{.backend = sp::Backend::Openkal};
    with_itself(sandbox.mounts);
    sandbox.mounts.insert(sandbox.mounts.end(), {{MountKind::Dev, "", "/dev"}, {MountKind::Proc, "", "/proc"},
        {MountKind::RoBind, store.string(), store.string()}, {MountKind::Tmpfs, "", "/work"}});
    sandbox.cwd = "/work";
    sandbox.unshare_net = true;
    auto within = confine::within(sandbox, own);
    expect(fatal(within.has_value())) << (within ? "" : within.error());
    confine::Start start;
    start.argv = child_command("held", std::vector<std::string>{"r:" + (store / "tool").string(), "w:" + (store / "tool").string(), "w:" + (store / "more").string(),
                                        "r:" + secret.string(), "w:/work/made", "w:/made", "p:"});
    for (const auto& [name, value] : tk::inherited_env()) start.env.emplace_back(name, value);
    start.within = std::move(*within);
    auto started = confine::start(std::move(start));
    expect(fatal(started.has_value())) << (started ? "" : started.error());
    auto found = answers(*started);
    expect(eq(found["r:" + (store / "tool").string()], "tool"));
    expect(eq(found["w:" + (store / "tool").string()], "no") && eq(found["w:" + (store / "more").string()], "no"));
    expect(eq(found["r:" + secret.string()], "-")) << "a file outside its places";
    expect(eq(found["w:/work/made"], "yes") && eq(found["w:/made"], "no"));
    expect(!found["p:"].empty() && std::stoi(found["p:"]) <= 3) << "programs outside: " << found["p:"];
    expect(eq(tk::read_file(store / "tool"), "tool"));
    auto status = started->backend().wait();
    expect(status.has_value() && status->success());
}};

// A runtime put beside the libraries of a system that has another: the directory has its own files and the one added,
// also where the start finds the host's /run.
UTest SubosPlaces__AFileIsAddedToADirectoryOfTheHosts{"SubosPlaces.AFileIsAddedToADirectoryOfTheHosts", tag{"area:subos"}, clause{"SUBOS-HELD-BY-OPENKAL"}, only{mcpplibs::mtest::platform::linux}, [] {
    if (const auto missing = confine::cannot_hold(); !missing.empty()) skip("openkal holds no program here: " + missing);
    const auto home = tk::Home::isolated("added");
    const auto lib = home.root() / "lib", own = home.root() / "own", loader = home.root() / "loader";
    tk::write_file(lib / "theirs", "theirs");
    tk::write_file(loader, "loader");
    fs::create_directories(own);
    sp::SandboxSpec sandbox{.backend = sp::Backend::Openkal};
    with_itself(sandbox.mounts);
    sandbox.mounts.insert(sandbox.mounts.end(), {{MountKind::Dev, "", "/dev"}, {MountKind::Proc, "", "/proc"}, {MountKind::RoBind, "/run", "/run"},
        {MountKind::TmpOverlay, lib.string(), lib.string()}, {MountKind::RoBind, loader.string(), (lib / "ld.so").string()}, {MountKind::Tmpfs, "", "/work"}});
    // As many as a runtime has: they take one place of the few a start is given.
    for (int i = 0; i < 40; ++i) sandbox.mounts.push_back({MountKind::RoBind, loader.string(), (lib / std::format("lib{}.so", i)).string()});
    fs::create_directories(home.root() / "laid");
    const auto laid = places::lay_out(sandbox.mounts, home.root() / "laid");
    expect(fatal(laid.has_value())) << (laid ? "" : laid.error());
    expect(le(std::ranges::count_if(*laid, [](const places::Place& p) { return p.at.starts_with("/.given/"); }), 2));
    sandbox.cwd = "/work";
    auto within = confine::within(sandbox, own);
    expect(fatal(within.has_value())) << (within ? "" : within.error());
    confine::Start start;
    start.argv = child_command("held", std::vector<std::string>{"r:" + (lib / "theirs").string(), "r:" + (lib / "ld.so").string(), "r:" + (lib / "lib39.so").string()});
    for (const auto& [name, value] : tk::inherited_env()) start.env.emplace_back(name, value);
    start.within = std::move(*within);
    auto started = confine::start(std::move(start));
    expect(fatal(started.has_value())) << (started ? "" : started.error());
    auto found = answers(*started);
    expect(eq(found["r:" + (lib / "theirs").string()], "theirs"));
    expect(eq(found["r:" + (lib / "ld.so").string()], "loader") && eq(found["r:" + (lib / "lib39.so").string()], "loader"));
    expect(!fs::exists(lib / "ld.so")) << "the host's directory has what it had";
    auto status = started->backend().wait();
    expect(status.has_value() && status->success());
}};

UTest SubosPlaces__OpenkalIsTakenWhereItHoldsAllThatIsAsked{"SubosPlaces.OpenkalIsTakenWhereItHoldsAllThatIsAsked", tag{"area:subos"}, clause{"SUBOS-HELD-BY-OPENKAL"}, only{mcpplibs::mtest::platform::linux}, [] {
    using luban::subos::policy::Preset;
    const auto home = tk::Home::isolated("held-select");
    const luban::subos::HomeView view{.home = home.dir()};
    const auto caps = [](bool openkal, bool bwrap) {
        luban::subos::caps::Caps c{.platform = "linux", .openkal = openkal, .openkal_missing = openkal ? "" : "nothing here holds a program"};
        if (bwrap) c.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture", .usable = true};
        return c;
    };
    const auto compiled = [&](const luban::subos::caps::Caps& c, luban::subos::policy::Net net, std::optional<sp::Backend> named = {},
                              Preset preset = Preset::Dev) {
        auto policy = luban::subos::policy::preset(preset);
        policy.net = net;
        if (net == luban::subos::policy::Net::Proxy) policy.proxy = "socks5h://127.0.0.1:1080";
        return luban::subos::backend::compile(policy, view, c, {.instance = "e", .instance_dir = home.dir() / "subos/e", .user = "user", .argv = {"true"}, .preferred = named});
    };
    using luban::subos::policy::Net;
    auto both = compiled(caps(true, true), Net::Host);
    expect(fatal(both.has_value()));
    expect(both->backend == sp::Backend::Openkal);
    expect(eq(luban::subos::boundary::to_string(luban::subos::boundary::of(*both).boundary), "kernel"));
    auto cut = compiled(caps(true, true), Net::None);
    expect(cut && cut->backend == sp::Backend::Openkal && cut->unshare_net);
    // A network of its own is joined by pasta or answered by the proxy's relay: no other backend takes part.
    auto pasta = caps(true, true);
    pasta.pasta = "/usr/bin/pasta";
    const auto nat = compiled(pasta, Net::Nat), proxy = compiled(caps(true, true), Net::Proxy);
    expect(nat && nat->backend == sp::Backend::Openkal && nat->net_nat && nat->unshare_net);
    expect(proxy && proxy->backend == sp::Backend::Openkal && proxy->net_proxy && proxy->unshare_net);
    // Names are asked of the address pasta answers at: the host's resolver is often on its loopback, out of reach there.
    luban::subos::network::place_resolver(view);
    const auto asks = compiled(pasta, Net::Nat);
    expect(asks && std::ranges::count(asks->mounts, "/etc/resolv.conf", &sp::MountOp::dst) == 1);
    expect(asks && std::ranges::contains(asks->mounts, sp::MountOp{MountKind::RoBind, view.nat_resolver().generic_string(), "/etc/resolv.conf"}));
    expect(eq(luban::subos::network::resolver_for_nat("# by hand\nnameserver 127.0.0.53\nnameserver 9.9.9.9\nnameserver ::1\noptions edns0\nsearch lan\n"),
              "nameserver 169.254.1.1\nnameserver 9.9.9.9\noptions edns0\nsearch lan\n"));
    // Without pasta it says so, and which package has it.
    const auto alone = compiled(caps(true, false), Net::Nat);
    const auto& without = alone ? alone->degraded : alone.error().missing;
    expect(eq(luban::subos::backend::package_that_gives(without).value_or(""), "passt"));
    // Where the system gives no name space and okrun starts it, a network is used or cut and never one of its own.
    auto through = pasta;
    through.bwrap.reset();
    through.openkal_through = {"/opt/okrun", "--", "/opt/xlings.oke"};
    const auto cut_through = compiled(through, Net::None), nat_through = compiled(through, Net::Nat);
    expect(cut_through && cut_through->unshare_net && eq(cut_through->through, through.openkal_through));
    expect(nat_through && !nat_through->net_nat && !nat_through->unshare_net && std::ranges::contains(nat_through->degraded, "net", &sp::Unmet::dimension));
    expect(!compiled(through, Net::Proxy));
    // What it does not hold is another's, where there is one; and is said where there is none.
    const auto named = compiled(pasta, Net::Nat, {}, Preset::Private);
    expect(named && named->backend == sp::Backend::Bwrap && named->net_nat);
    auto no_bwrap = pasta;
    no_bwrap.bwrap.reset();
    const auto unnamed = compiled(no_bwrap, Net::Nat, {}, Preset::Private);
    expect(unnamed && unnamed->backend == sp::Backend::Openkal && unnamed->net_nat);
    expect(unnamed && std::ranges::contains(unnamed->degraded, "identity", &sp::Unmet::dimension));
    // What was to stay in memory is not put on a disk.
    const auto refused_for = [](const auto& outcome) { return outcome ? std::string("entered") : outcome.error().missing.front().dimension + ": " + outcome.error().missing.front().fix; };
    sp::Request kept{.instance = "e", .instance_dir = home.dir() / "subos/e", .user = "user", .argv = {"true"}};
    kept.storage = sp::Storage::Tmpfs;
    const auto dev = luban::subos::policy::preset(Preset::Dev);
    expect(eq(refused_for(luban::subos::backend::compile(dev, view, caps(true, false), kept)), "storage: xlings install bwrap"));
    const auto in_memory = luban::subos::backend::compile(dev, view, caps(true, true), kept);
    expect(in_memory && in_memory->backend == sp::Backend::Bwrap);
    // A file to be shown in a directory that is written is bwrap's to show, but for the one it has at that name.
    const auto project = home.root() / "project", other = home.root() / "other";
    tk::write_file(project / "made", "m");
    tk::write_file(other / "file", "f");
    auto shown = dev;
    shown.mounts.push_back({.src = project.string(), .dst = "/work", .rw = true, .mode_given = true});
    auto same = shown;
    same.mounts.push_back({.src = (project / "made").string(), .dst = "/work/made", .rw = true, .mode_given = true});
    shown.mounts.push_back({.src = (other / "file").string(), .dst = "/work/file", .rw = true, .mode_given = true});
    auto plain = kept;
    plain.storage = sp::Storage::Shared;
    const auto beside = luban::subos::backend::compile(shown, view, caps(true, true), plain), at_its_name = luban::subos::backend::compile(same, view, caps(true, true), plain);
    expect(beside && beside->backend == sp::Backend::Bwrap);
    expect(at_its_name && at_its_name->backend == sp::Backend::Openkal);
    // The clipboard's tools, where they are granted, are linked inside: into a directory of the start's own, first on PATH.
    auto granted = dev;
    granted.grants.insert("clipboard");
    const auto bridged = luban::subos::backend::compile(granted, view, caps(true, false), plain);
    expect(fatal(bridged && bridged->backend == sp::Backend::Openkal));
    expect(std::ranges::contains(bridged->mounts, sp::MountOp{MountKind::Tmpfs, "", "/run/xlings/bin"}));
    expect(bridged->env.at("PATH").starts_with("/run/xlings/bin:") && bridged->env.contains("XLINGS_CLIPBOARD_BRIDGE"));
    // A bwrap that is here and cannot start is not to be installed again.
    auto unusable = caps(true, true);
    unusable.bwrap->usable = false;
    const auto past = luban::subos::backend::compile(dev, view, unusable, kept), lacking = luban::subos::backend::compile(dev, view, caps(true, false), kept);
    expect(eq(refused_for(past), "storage: xlings self doctor --isolation --fix"));
    expect(fatal(!past && !lacking));
    expect(eq(luban::subos::backend::package_that_gives(lacking.error().missing).value_or(""), "bwrap"));
    expect(!luban::subos::backend::package_that_gives(past.error().missing));
    // A declared environment's program is started as it is: a network that is set up before a program runs is refused
    // there, and the program never finds the system's instead.
    auto declared = plain;
    declared.environment = true;
    for (const auto net : {Net::Nat, Net::Proxy}) {
        auto policy = dev;
        policy.net = net;
        policy.proxy = "socks5h://127.0.0.1:1080";
        for (const auto& c : {pasta, no_bwrap}) expect(!luban::subos::backend::compile(policy, view, c, declared));
    }
    // A system's own root says what it needs, and not that nothing holds a program.
    auto root = kept;
    root.storage = sp::Storage::Shared;
    root.root = home.dir() / "subos/e/rootfs";
    expect(eq(refused_for(luban::subos::backend::compile(dev, view, caps(true, false), root)), "root: xlings install bwrap"));
    expect(compiled(caps(true, true), Net::Host, sp::Backend::Bwrap)->backend == sp::Backend::Bwrap) << "by its name";
    expect(compiled(caps(false, true), Net::Host)->backend == sp::Backend::Bwrap);
}};

// Held by its directories and not by a name space: a file put in the place of another is found, for the directory that stands for
// the host's is the start's own and is kept as that one is.
UTest SubosPlaces__AFileThatIsReplacedIsFoundWithoutANameSpace{"SubosPlaces.AFileThatIsReplacedIsFoundWithoutANameSpace", tag{"area:subos"}, clause{"SUBOS-FILES-FOLLOWED"}, except{mcpplibs::mtest::platform::windows}, [] {
    const auto home = tk::Home::isolated("parts");
    const auto host = home.root() / "host", own = home.root() / "own", empty = own / "empty-1", root = own / "root-1";
    for (const auto& d : {host / "data", host / "logs", host / "config/mine", empty, root}) fs::create_directories(d);
    tk::write_file(host / "state.json", "one");
    fs::create_symlink("data", host / "latest");
    tk::write_file(host / "logs/private", "x");
    tk::write_file(host / "config/shell", "s");
    std::vector<places::Place> given{{"/", root, false}, {"/h", host, false}, {"/h/config/mine", empty, true}, {"/h/logs", empty, true}};
    const auto followed = places::by_parts(given, own);
    expect(fatal(eq(followed.size(), 2u)));
    const auto from = [&](std::string_view at) {
        const auto it = std::ranges::find(given, at, &places::Place::at);
        return it == given.end() ? fs::path{} : it->from;
    };
    const auto files = from("/h");
    expect(files != host && from("/h/data") == host / "data" && from("/h/logs") == empty && from("/h/config/mine") == empty && from("/") == root);
    expect(from("/h/config") != host / "config" && eq(tk::read_file(from("/h/config") / "shell"), "s"));
    expect(eq(tk::read_file(files / "state.json"), "one") && fs::read_symlink(files / "latest") == "data");
    for (const auto* name : {"data", "logs", "config"}) expect(fs::is_directory(files / name) && fs::is_empty(files / name)) << name;
    // A new file by a new name is put in its place, a link leads elsewhere, one is gone and one is new.
    tk::write_file(host / "state.json.new", "two");
    fs::rename(host / "state.json.new", host / "state.json");
    fs::remove(host / "latest");
    fs::create_symlink("config", host / "latest");
    tk::write_file(host / "added", "a");
    for (const auto& f : followed) places::follow(f);
    expect(eq(tk::read_file(files / "state.json"), "two") && fs::read_symlink(files / "latest") == "config" && eq(tk::read_file(files / "added"), "a"));
    fs::remove(host / "added");
    for (const auto& f : followed) places::follow(f);
    expect(!fs::exists(files / "added"));
}};

UTest SubosPlaces__AStartThatNothingHoldsSaysWhatItIsToldAndWhatIsMissing{"SubosPlaces.AStartThatNothingHoldsSaysWhatItIsToldAndWhatIsMissing", tag{"area:subos"}, clause{"SUBOS-AGREED"}, [] {
    using luban::subos::policy::Preset;
    const auto home = tk::Home::isolated("agreed");
    const luban::subos::HomeView view{.home = home.dir()};
    const auto dir = home.dir() / "subos/e";
    const auto compiled = [&](std::string platform, std::string missing, std::string fix, Preset preset = Preset::Dev, bool kernel_only = false,
                              std::vector<luban::subos::policy::Mount> mounts = {}) {
        auto policy = luban::subos::policy::preset(preset);
        policy.net = luban::subos::policy::Net::Host;
        policy.mounts = std::move(mounts);
        luban::subos::caps::Caps c{.platform = std::move(platform), .openkal = false, .openkal_missing = std::move(missing), .openkal_fix = std::move(fix)};
        if (c.platform == "linux") c.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture", .usable = false};
        return luban::subos::backend::compile(policy, view, c, {.instance = "e", .instance_dir = dir, .user = "user", .argv = {"true"}, .kernel_only = kernel_only});
    };
    // The same on every system: told what is its own, and it is said that nothing holds the files and the programs.
    for (const std::string platform : {"linux", "macos", "windows"}) {
        const auto told = compiled(platform, "this kernel has no Landlock", "");
        expect(fatal(told.has_value())) << platform;
        expect(told->backend == sp::Backend::Agreed && told->mounts.empty());
        expect(eq(told->env.at(platform == "windows" ? "USERPROFILE" : "HOME"), platform == "windows" ? (dir / "home/user").string() : (dir / "home/user").generic_string()));
        const auto held = luban::subos::boundary::of(*told);
        expect(held.boundary == luban::subos::boundary::Boundary::Agreed && held.by_kernel.empty());
        for (const std::string dimension : {"fs", "pid"}) {
            const auto lacks = std::ranges::find(held.otherwise, dimension, &sp::Unmet::dimension);
            expect(fatal(lacks != held.otherwise.end())) << platform << " " << dimension;
            expect(eq(lacks->reason, "this kernel has no Landlock"));
        }
    }
    // A package that would hold it is asked for first; what has to be held is refused, and so is a place given another name.
    const auto package = compiled("linux", "its names are given by okrun", "xlings install okrun");
    expect(!package && eq(luban::subos::backend::package_that_gives(package.error().missing).value_or(""), "okrun"));
    const auto later = compiled("linux", "its names are given by a later okrun", "xlings update okrun");
    expect(!later && eq(luban::subos::backend::package_that_gives(later.error().missing).value_or(""), "okrun"));
    expect(!compiled("linux", "no", "", Preset::Dev, true) && !compiled("linux", "no", "", Preset::Private));
    expect(!compiled("linux", "no", "", Preset::Dev, false, {{.src = home.dir().generic_string(), .dst = "/elsewhere", .rw = true, .mode_given = true}}));
}};

// Where this program's openkal holds no start, another program is given the plan and the program after it: in the place of a
// backend's command, and with the same answer.
UTest SubosPlaces__AStartIsHeldByAnotherProgram{"SubosPlaces.AStartIsHeldByAnotherProgram", tag{"area:subos"}, clause{"SUBOS-HELD-BY-OPENKAL"}, only{mcpplibs::mtest::platform::linux}, [] {
    namespace confine = luban::subos::confine;
    const confine::Within within{.places = {{.at = "/", .from = "/", .write = false}, {.at = "/w", .from = "/tmp", .write = true}}, .network = false, .work = "/w",
                                 .through = {"/bin/sh", "-c", "[ \"$1\" = __held-start ] && [ \"$3\" = streams ] || exit 90; printf %s \"$2\" | grep -q '\"at\":\"/w\"' || exit 91; shift 3; exec \"$@\"", "runner"}};
    const auto again = confine::within_from_json(confine::to_json(within));
    expect(eq(again.through, within.through) && eq(again.work, within.work) && again.network == within.network && eq(again.places.size(), std::size_t{2}));
    const auto ended = confine::run(within, {"/bin/sh", "-c", "exit 7"}, {{"PATH", "/usr/bin:/bin"}});
    expect(fatal(ended.has_value()));
    expect(eq(ended->shell_code(), 7));
}};
