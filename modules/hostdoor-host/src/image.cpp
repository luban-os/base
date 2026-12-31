// An image. What Linux keeps as files it reads there -- who this program runs as, the user database -- and the names a
// person's environment holds it reads on every system; the rest is a host program's, reached over a channel
// (hostdoor::start).
module luban.hostdoor.host;

import std;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace luban::hostdoor::host::system {

namespace {

constexpr std::string_view kWhy = "no host system here: an image asks a host's door over a channel";

bool on_linux() { return os::host() == os::platform::linux; }

std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string_view env(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

}  // namespace

Who who() {
    Who w;
    if (auto home = os::dirs::home(); home) w.home = *home;
    if (on_linux()) {
        const auto users = text_of("/etc/passwd");
        if (const auto as = running_as(text_of("/proc/self/status"))) {
            w.uid = as->uid;
            w.gid = as->gid;
            w.admin = as->effective == 0;
            if (const auto account = account_of(users, as->uid)) {
                w.user = account->name;
                if (w.home.empty()) w.home = account->home;
            }
        }
        if (w.admin) w.invoker = parse_sudo(env("SUDO_UID"), env("SUDO_GID"), env("SUDO_USER"));
        if (w.invoker)
            if (const auto account = account_of(users, w.invoker->uid)) w.invoker_home = account->home;
    }
    for (const auto* name : {"USER", "LOGNAME", "USERNAME"})
        if (w.user.empty()) w.user = env(name);
    return w;
}

std::filesystem::path home_of(std::string_view user) {
    const auto account = account_of(text_of("/etc/passwd"), user);
    return account ? account->home : std::filesystem::path{};
}

std::optional<std::uint32_t> owner(const std::filesystem::path&) { return std::nullopt; }
std::optional<std::string> own(const std::filesystem::path&, std::uint32_t, std::uint32_t, bool) { return std::string(kWhy); }
bool writable(const std::filesystem::path&) { return false; }
bool file_executable(const std::filesystem::path&) { return false; }
std::optional<std::string> set_executable(const std::filesystem::path&, bool) { return std::string(kWhy); }
bool rights_without_question() { return false; }
int run_with_rights(const std::vector<std::string>&) { return 126; }
bool end_program(std::uint64_t, std::chrono::milliseconds) { return false; }
std::optional<std::string> restart_user_space() { return std::string(kWhy); }

std::optional<std::string> unanswered(std::string_view verb) {
    if (verb == "writable" || verb == "can_ask" || verb == "identity") return std::nullopt;
    if (on_linux() && (verb == "home_of" || verb == "devices")) return std::nullopt;
    return std::string(kWhy);
}

}  // namespace luban::hostdoor::host::system
