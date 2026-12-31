// The host door's provider on this system (design 2026-12-12-host-door-design.md, D2, HD7): it
// answers who the program runs as, owners and the user database where the system has them, and
// asks for administrator rights only where somebody may and can be asked -- recording each request.
import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;
namespace tk = luban::testkit;
namespace cap = luban::testkit::cap;

namespace {

std::filesystem::path scratch(std::string_view name) {
    auto dir = std::filesystem::temp_directory_path() / std::format("hostdoor-host-{}-{}", name, std::random_device{}());
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

}  // namespace

UTest HostDoorHost__WhoAndWhere{"HostDoorHost.WhoAndWhere", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-IDENTITY"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    auto id = door.call("identity");
    expect(fatal(static_cast<bool>(id))) << id.reason;
    expect(!id.value.value("home", std::string()).empty());
    const auto dir = scratch("who");
    auto w = door.call("writable", hostdoor::json{{"path", dir.string()}});
    expect(w && w.value.value("writable", false));
    if constexpr (os::is_posix) {
        expect(!id.value.value("user", std::string()).empty());
        auto o = door.call("owner", hostdoor::json{{"path", dir.string()}});
        expect(fatal(static_cast<bool>(o))) << o.reason;
        expect(eq(o.value.value("uid", 1u << 31), id.value.value("uid", 0u)));
        auto own = door.call("own", hostdoor::json{{"path", dir.string()}, {"uid", id.value.value("uid", 0u)},
                                                    {"gid", id.value.value("gid", 0u)}, {"tree", true}});
        expect(static_cast<bool>(own)) << own.reason;
        auto home = door.call("home_of", hostdoor::json{{"user", id.value.value("user", std::string())}});
        expect(static_cast<bool>(home)) << home.reason;
    } else {
        expect(door.unavailable("owner").has_value());
        expect(door.call("own").kind == hostdoor::Answer::Kind::Unavailable);
    }
    std::filesystem::remove_all(dir);
}};

// What an image reads in the place of a call: the kernel's own account of a program, and the user database's text.
UTest HostDoorHost__WhoIsReadFromWhatLinuxKeepsAsFiles{"HostDoorHost.WhoIsReadFromWhatLinuxKeepsAsFiles", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-IDENTITY"}, [] {
    namespace host = hostdoor::host;
    const auto as = host::running_as("Name:\tx\nUid:\t1000\t0\t0\t0\nGid:\t100\t0\t0\t0\nGroups:\t4 24\n");
    expect(fatal(as.has_value()));
    expect(as->uid == 1000u && as->effective == 0u && as->gid == 100u);
    expect(!host::running_as("Name:\tx\nUid:\t1000\t0\n").has_value()) << "no group: it is not whole";
    expect(!host::running_as("").has_value());

    constexpr std::string_view users = "root:x:0:0:root:/root:/bin/sh\n# a remark\nbroken:x:one:1::/b:/bin/sh\n"
                                       "one:x:1000:100:One,,,:/home/one:/bin/sh\nshort:x:7\ntwo:x:1001:100::/srv/two:";
    const auto one = host::account_of(users, 1000u);
    expect(fatal(one.has_value()));
    expect(one->name == "one" && one->gid == 100u && one->home == "/home/one");
    const auto two = host::account_of(users, "two");
    expect(two.has_value() && two->home == "/srv/two") << "the last line has no end of line, and its shell is empty";
    expect(!host::account_of(users, "broken") && !host::account_of(users, "short") && !host::account_of(users, 7u));
    expect(!host::account_of(users, std::string_view{}).has_value());

    if constexpr (os::is_linux) {
        std::ifstream in("/proc/self/status", std::ios::binary);
        const auto here = host::running_as(std::string{std::istreambuf_iterator<char>(in), {}});
        const auto provider = host::provider();
        hostdoor::Client door{hostdoor::in_process(provider)};
        const auto id = door.call("identity");
        expect(fatal(here.has_value() && id));
        expect(eq(here->uid, id.value.value("uid", 1u << 31)));
        expect(eq(here->gid, id.value.value("gid", 1u << 31)));
        expect(eq(here->effective == 0, id.value.value("admin", false)));
    }
}};

UTest HostDoorHost__NobodyToAskRunsNothing{"HostDoorHost.NobodyToAskRunsNothing", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-ELEVATE-RECORDED"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    auto id = door.call("identity");
    expect(fatal(static_cast<bool>(id)));
    const auto dir = scratch("elevate");
    const auto marker = dir / "ran";
    const auto log = dir / "logs" / "elevation.ndjson";
    std::vector<std::string> argv;
    if constexpr (os::is_windows) argv = {"cmd.exe", "/c", "type nul > " + marker.string()};
    else argv = {"/bin/sh", "-c", "touch '" + marker.string() + "'"};
    auto a = door.call("elevate", hostdoor::json{{"argv", argv}, {"purpose", "a test of nobody to ask"},
                                                  {"log", log.string()}, {"ask", false}});
    expect(fatal(static_cast<bool>(a))) << a.reason;
    std::ifstream in(log);
    std::string line;
    expect(fatal(static_cast<bool>(std::getline(in, line)))) << "nothing recorded at " << log.string();
    in.close();   // a file still open cannot be removed on Windows
    const auto rec = hostdoor::json::parse(line);
    expect(eq(rec.value("purpose", std::string()), std::string("a test of nobody to ask")));
    if (id.value.value("admin", false) || a.value.value("exit", 0) != hostdoor::host::kNobodyToAsk) {
        // Rights held, or granted without a question (a machine whose sudo asks nothing): it ran.
        expect(std::filesystem::exists(marker));
    } else {
        expect(!std::filesystem::exists(marker));
        expect(eq(rec.value("refused", std::string()), std::string("nobody to ask")));
    }
    std::filesystem::remove_all(dir);
}};

// A program this one did not start is ended by its identifier (a keeper an older xlings left):
// here one this case started, which the door does not know from any other.
UTest HostDoorHost__AProgramIsEndedByItsIdentifier{"HostDoorHost.AProgramIsEndedByItsIdentifier", tag{"area:hostdoor"}, clause{"HOSTDOOR-HOST-END-PROGRAM"}, [] {
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    os::process::spawn_options o;
    if constexpr (os::is_windows) {
        o.program = std::filesystem::path(std::getenv("SystemRoot") ? std::getenv("SystemRoot") : "C:\\Windows")
                    / "System32" / "PING.EXE";
        o.args = {"-n", "60", "127.0.0.1"};
    } else {
        o.program = "/bin/sleep";
        o.args = {"60"};
    }
    o.in = o.out = o.err = os::process::stdio::null;
    auto child = os::process::process::spawn(o);
    expect(fatal(static_cast<bool>(child))) << (child ? std::string() : child.error().message());
    const auto began = std::chrono::steady_clock::now();
    auto a = door.call("end_program", hostdoor::json{{"id", child->id()}, {"grace_ms", 2000}});
    expect(fatal(static_cast<bool>(a))) << a.reason;
    expect(a.value.value("ended", false));
    expect(lt(std::chrono::steady_clock::now() - began, std::chrono::seconds(10)));
    expect(static_cast<bool>(child->wait()));
    expect(door.call("end_program").kind == hostdoor::Answer::Kind::Failed) << "no program named";
    // Only a Linux machine's init is asked; elsewhere the verb says why it is not answered. (On
    // Linux it is not called: a case run as root would ask this machine's init.)
    if constexpr (!os::is_linux) expect(door.unavailable("restart_user_space").has_value());
}};

UTest HostDoorHost__TheDevicesOfAKindAreTheNodesThisMachineHas{"HostDoorHost.TheDevicesOfAKindAreTheNodesThisMachineHas", tag{"area:hostdoor"}, clause{"ISO-GPU-DOOR"}, [] {
    // The answer from what exists: WSL's GPU alone is a GPU; none at all is an empty list.
    const auto wsl = hostdoor::host::device_nodes("gpu", [](const std::string& p) { return p == "/dev/dxg"; });
    expect(fatal(static_cast<bool>(wsl)));
    expect(eq(wsl->nodes, std::vector<std::string>{"/dev/dxg"}));
    expect(eq(wsl->views, std::vector<std::string>{"/sys"}));
    const auto none = hostdoor::host::device_nodes("gpu", [](const std::string&) { return false; });
    expect(fatal(static_cast<bool>(none)));
    expect(static_cast<bool>(none->nodes.empty()));
    expect(!static_cast<bool>(hostdoor::host::device_nodes("camera", [](const std::string&) { return true; })));
    // The verb: answered where a sandbox binds a node (Linux), declined with its reason elsewhere.
    const auto provider = hostdoor::host::provider();
    hostdoor::Client door{hostdoor::in_process(provider)};
    if constexpr (os::is_linux) {
        auto a = door.call("devices", hostdoor::json{{"kind", "gpu"}});
        expect(fatal(static_cast<bool>(a))) << a.reason;
        expect(a.value.at("nodes").is_array());
        expect(door.call("devices", hostdoor::json{{"kind", "camera"}}).kind == hostdoor::Answer::Kind::Failed);
    } else {
        expect(door.unavailable("devices").has_value());
    }
}};

