// In an image, with no door: who it runs as is read where Linux keeps it as files (design 2026-12-30, D317). What the
// kernel and the database say is asked of the programs of the system, so the two answers are of two sources.
import std;
import luban.hostdoor;
import luban.hostdoor.host;
import mcpplibs.os;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace hostdoor = luban::hostdoor;
namespace os = mcpplibs::os;

namespace {

// What `id <option>` prints, or nothing where the machine has no `id`.
std::optional<std::string> id(std::string_view option) {
    const auto done = os::process::run({.program = "id", .args = {std::string(option)}});
    if (!done || done->status.shell_code() != 0) return std::nullopt;
    auto text = done->out;
    while (!text.empty() && text.back() == '\n') text.pop_back();
    return text;
}

}  // namespace

UTest HostDoorImage__WhoIsReadWithNoDoor{"HostDoorImage.WhoIsReadWithNoDoor", clause{"HOSTDOOR-HOST-IDENTITY"}, [] {
    if constexpr (!os::is_openkal) skip("what a program of the system answers is all of it: this is of an image");
    const auto provider = hostdoor::host::provider();
    hostdoor::Client here{hostdoor::in_process(provider)};
    const auto who = here.call("identity");
    expect(fatal(static_cast<bool>(who))) << who.reason;
    expect(!who.value.value("home", std::string()).empty());
    if (os::host() != os::platform::linux) {
        expect(!who.value.contains("uid")) << "a number is the system's program to tell";
        expect(here.call("home_of", hostdoor::json{{"user", "root"}}).kind == hostdoor::Answer::Kind::Unavailable);
        return;
    }
    const auto uid = id("-u"), gid = id("-g"), name = id("-un");
    if (!uid || !gid || !name) skip("no `id` on this machine");
    expect(eq(std::to_string(who.value.value("uid", 0u)), *uid));
    expect(eq(std::to_string(who.value.value("gid", 0u)), *gid));
    expect(eq(who.value.value("user", std::string()), *name));
    expect(eq(who.value.value("admin", false), *uid == "0"));
    const auto root = here.call("home_of", hostdoor::json{{"user", "root"}});
    expect(root && root.value.value("home", std::string()) == "/root") << root.reason;
    expect(here.call("home_of", hostdoor::json{{"user", "nobody-of-this-name"}}).kind == hostdoor::Answer::Kind::Failed);
    expect(static_cast<bool>(here.call("devices", hostdoor::json{{"kind", "gpu"}})));
    expect(here.call("owner", hostdoor::json{{"path", "/"}}).kind == hostdoor::Answer::Kind::Unavailable);
}};
