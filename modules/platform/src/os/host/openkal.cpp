// luban.platform:os in an image (`<arch>-openkal`): what the host door will answer (os.cppm), here
// from mcpplibs.os alone. An image runs on every system a loader runs upon, so nothing of one
// system's is called: what openkal does not define (owners, the user database, the administrator
// identity, the terminal's background) answers "not known", and the caller's portable path
// applies. The manifest selects this unit for the openkal targets.
module;

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

module luban.platform;

import std;
import mcpplibs.os;
import luban.hostdoor;

namespace os = mcpplibs::os;

namespace luban::platform_impl {

// The C library's own environment, which the image's C library keeps. Windows' names have no
// case; replacing one keeps its single entry there, as the native host does.
void set_env_variable(const std::string& key, const std::string& value) {
    if (os::host() == os::platform::windows) {
        const auto upper = [](char c) {
            return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        };
        std::string existing;
        for (char** e = environ; e && *e; ++e) {
            const std::string_view entry(*e);
            const auto eq = entry.find('=');
            if (eq == std::string_view::npos || eq != key.size()) continue;
            bool same = true;
            for (std::size_t i = 0; i < eq; ++i)
                if (upper(entry[i]) != upper(key[i])) { same = false; break; }
            if (same) { existing = std::string(entry.substr(0, eq)); break; }
        }
        if (!existing.empty() && existing != key) ::unsetenv(existing.c_str());
    }
    ::setenv(key.c_str(), value.c_str(), 1);
}

std::string user_ui_language() { return {}; }

void init_console_output() {
    (void)os::terminal::sequences(os::terminal::stream::out);
    (void)os::terminal::sequences(os::terminal::stream::err);
}

std::optional<bool> query_terminal_is_light() { return std::nullopt; }

bool create_dir_link(const std::filesystem::path& target, const std::filesystem::path& link, std::string& error) {
    auto made = os::fs::create_link(target, link, true);
    if (!made) error = made.error().message();
    return made.has_value();
}

bool create_directory_link(const std::filesystem::path& link, const std::filesystem::path& target) {
    std::error_code ec;
    if (std::filesystem::is_symlink(link, ec)) std::filesystem::remove(link, ec);
    else if (std::filesystem::exists(link, ec)) std::filesystem::remove_all(link, ec);
    std::string error;
    return create_dir_link(target, link, error);
}

std::optional<std::filesystem::path> dir_link_target(const std::filesystem::path& p) {
    auto target = os::fs::read_link(p);
    if (!target) return std::nullopt;
    std::filesystem::path named = os::fs::from_utf8(*target);
    if (named.is_relative()) named = p.parent_path() / named;
    return named.lexically_normal();
}

// A name that cannot be removed because another process holds it (a running executable on
// Windows) can still be renamed aside; the caller rewrites the freed name and the displaced copy
// is swept once nothing maps it.
bool displace_locked_file(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(path, ec))) return true;
    fs::remove(path, ec);
    if (!fs::exists(fs::symlink_status(path, ec))) return true;
    ec.clear();
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto aside = path;
        aside += attempt == 0 ? std::string(".xlings.old")
                              : ".xlings.old" + std::to_string(attempt);
        if (fs::exists(fs::symlink_status(aside, ec))) { ec.clear(); continue; }
        ec.clear();
        if (os::fs::rename(path, aside, true).has_value()) return true;
    }
    return false;
}

luban::hostdoor::Client* image_host_door_client() {
    // The native entry's door, started once for a host question the image's volume cannot answer.
    static luban::hostdoor::Client client = [] {
        const auto program = luban::platform::host_door_program();
        if (program.empty())
            return luban::hostdoor::Client{
                luban::hostdoor::unreachable("no host door program was given to this image")};
        std::vector<std::pair<std::string, std::string>> env;
        for (const auto& [name, value] : luban::platform::environment()) env.emplace_back(name, value);
        return luban::hostdoor::Client{luban::hostdoor::start(program, {"__door"}, std::move(env))};
    }();
    return &client;
}

bool file_is_executable(const std::filesystem::path& path) {
    const auto caps = os::fs::caps(path.parent_path());
    if (caps && caps->executable) {
        std::error_code ec;
        const auto perms = std::filesystem::status(path, ec).permissions();
        if (ec) return false;
        return (perms & (std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec
                         | std::filesystem::perms::others_exec)) != std::filesystem::perms::none;
    }
    auto answer = image_host_door_client()->call("file_executable", luban::hostdoor::json{{"path", path.string()}});
    if (!answer) return false;
    return answer.value.value("executable", false);
}

bool set_file_executable(const std::filesystem::path& path, bool executable) {
    if (os::fs::set_executable(path, executable)) return true;
    auto answer = image_host_door_client()->call("set_executable",
        luban::hostdoor::json{{"path", path.string()}, {"executable", executable}});
    return static_cast<bool>(answer);
}

bool atomic_replace_executable(const std::filesystem::path& src, const std::filesystem::path& dst) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(src, ec) || ec) return false;
    fs::create_directories(dst.parent_path(), ec);
    auto tmp = dst;
    tmp += ".xlings.new";
    fs::remove(tmp, ec);
    ec.clear();
    // mcpplibs.os's copy, which an image's C library cannot make over a name. Marked where a
    // file starts: an executable on a POSIX host, whichever volume the image saw; on Windows a
    // program is started by its name.
    if (!mcpplibs::os::fs::copy_file(src, tmp) || (luban::platform::on_posix() && !set_file_executable(tmp, true))) {
        fs::remove(tmp, ec);
        return false;
    }
    fs::rename(tmp, dst, ec);
    if (!ec) return true;
    // Replacing a running executable (Windows) cannot be done by a rename over it; displace the
    // occupant aside, rename the new file into the freed name, and restore on failure.
    if (!fs::exists(fs::symlink_status(dst, ec))) {
        fs::remove(tmp, ec);
        return false;
    }
    ec.clear();
    fs::path aside;
    bool displaced = false;
    for (int attempt = 0; attempt < 16 && !displaced; ++attempt) {
        aside = dst;
        aside += attempt == 0 ? std::string(".xlings.old")
                              : ".xlings.old" + std::to_string(attempt);
        if (fs::exists(fs::symlink_status(aside, ec))) { ec.clear(); continue; }
        ec.clear();
        displaced = os::fs::rename(dst, aside, true).has_value();
    }
    if (!displaced) {
        fs::remove(tmp, ec);
        return false;
    }
    ec.clear();
    fs::rename(tmp, dst, ec);
    if (ec) {
        (void)os::fs::rename(aside, dst, true);
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool atomic_swap_paths(const std::filesystem::path&, const std::filesystem::path&) { return false; }

std::optional<FileIdentity> file_identity(const std::filesystem::path& p) {
    auto id = os::fs::identity_of(p);
    if (!id) return std::nullopt;
    return FileIdentity{.device = id->volume, .index = id->index};
}

// The image cannot replace itself by another program on every system; the caller runs itself.
std::optional<int> handoff_exec(const std::filesystem::path&, int, char*[]) { return std::nullopt; }

// ── FileLock: mcpplibs.os' lock, kept behind the handle ──

namespace {
os::fs::lock* held_(std::intptr_t h) { return reinterpret_cast<os::fs::lock*>(h); }

// A program of Windows holds this lock by opening the file and sharing it with nobody (windows.cpp). An image that asks
// for it meanwhile is refused as it is for a file that is not its user's to write; that one can still be read.
bool held_without_sharing_(const std::filesystem::path& path) {
    std::error_code ec;
    return os::host() == os::platform::windows && std::filesystem::exists(path, ec) && !std::ifstream(path, std::ios::binary);
}
}  // namespace

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

bool FileLock::try_acquire(const std::filesystem::path& path, std::string& error) {
    release();
    error.clear();
    auto taken = os::fs::lock::acquire(path, os::fs::lock::kind::exclusive, false);
    if (!taken) {
        const auto held = taken.error().code == os::errc::again
            || (taken.error().code == os::errc::permission && held_without_sharing_(path));
        if (!held) error = std::format("failed to lock {}: {}", path.string(), taken.error().message());
        return false;
    }
    handle_ = reinterpret_cast<std::intptr_t>(new os::fs::lock(std::move(*taken)));
    return true;
}

bool FileLock::acquire(const std::filesystem::path& path,
                       std::chrono::milliseconds timeout,
                       const std::function<bool()>& cancelled,
                       std::string& error,
                       const std::function<void(std::chrono::milliseconds)>& onWait) {
    const auto started = std::chrono::steady_clock::now();
    const bool bounded = timeout.count() > 0;
    bool announced = false;
    auto lastSpoke = started;
    while (!try_acquire(path, error)) {
        if (!error.empty()) return false;
        if (cancelled && cancelled()) {
            error = "cancelled while waiting for cache lock";
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (bounded && now >= started + timeout) {
            error = std::format("timed out waiting for cache lock {}", path.string());
            return false;
        }
        if (onWait && (!announced || now - lastSpoke >= std::chrono::seconds{1})) {
            announced = true;
            lastSpoke = now;
            onWait(std::chrono::duration_cast<std::chrono::milliseconds>(now - started));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    return true;
}

void FileLock::release() {
    if (handle_ == -1) return;
    delete held_(handle_);
    handle_ = -1;
}

}  // namespace luban::platform_impl

// ── luban.platform: what platform.cpp asks of the system, in an image ──
// Programs and files through mcpplibs.os; descriptors of this process's own streams are not
// openkal's, so a capture or a diversion of them does nothing here.

namespace luban::platform {

bool is_quota_exceeded(std::error_code) { return false; }

int dup_stdout_fd() { return -1; }
int duplicate_descriptor(int) { return -1; }
int open_null() { return -1; }   // no descriptor; the stream made of it is none
bool write_fd(int fd, std::string_view data) {
    if (fd != 1 && fd != 2) return false;
    std::FILE* stream = fd == 1 ? stdout : stderr;
    return std::fwrite(data.data(), 1, data.size(), stream) == data.size() && std::fflush(stream) == 0;
}
void close_fd(int) {}
void divert_stderr_lines(std::function<bool(std::string_view)>, std::function<void(std::string_view)>) {}

StdoutCapture::StdoutCapture(std::function<void(std::string_view)>) {}
StdoutCapture::~StdoutCapture() {}

void unset_env_variable(const std::string& name) { ::unsetenv(name.c_str()); }


std::expected<std::string, std::error_code> read_file(const std::filesystem::path& path, std::size_t limit) {
    auto content = os::fs::read(path);
    if (!content) {
        if (content.error().code == os::errc::not_found)
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    if (content->size() > limit) content->resize(limit);
    return std::move(*content);
}

bool sync_file(const std::filesystem::path& path) { return os::fs::sync(path).has_value(); }

void sync_directory(const std::filesystem::path& dir) { (void)os::fs::sync(dir); }

std::optional<ChangeStamp> change_stamp(const std::filesystem::path&) { return std::nullopt; }

std::tm local_time(std::time_t t) {
    std::tm tm{};
    ::localtime_r(&t, &tm);
    return tm;
}

}  // namespace luban::platform

namespace luban::platform_impl {

int system_status_code(int raw) { return raw; }

std::FILE* create_new_file(const std::filesystem::path& path, bool& taken) {
    std::error_code ec;
    taken = std::filesystem::exists(std::filesystem::symlink_status(path, ec));
    if (taken) return nullptr;
    return std::fopen(path.string().c_str(), "wbx");   // C11: fails when the name exists
}

bool flush_to_disk(std::FILE* fp) { return std::fflush(fp) == 0; }

std::error_code replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return ec;
}

}  // namespace luban::platform_impl

namespace luban::platform {

std::expected<bool, std::string> read_only_mount(const std::filesystem::path& path) {
    // The kernel's mount table (the same source fs_openkal reads a volume's type from): the
    // longest mount point that covers the path says whether it is mounted read-only.
    auto unescape = [](std::string_view field) {
        std::string out;
        for (std::size_t i = 0; i < field.size(); ++i) {
            if (field[i] != '\\' || i + 3 >= field.size()) {
                out.push_back(field[i]);
                continue;
            }
            unsigned value = 0;
            for (std::size_t k = 1; k <= 3; ++k) {
                const char c = field[i + k];
                if (c < '0' || c > '7') { value = 0; break; }
                value = value * 8 + static_cast<unsigned>(c - '0');
            }
            if (value == 0 || value > 0xff) {
                out.push_back(field[i]);
                continue;
            }
            out.push_back(static_cast<char>(value));
            i += 3;
        }
        return out;
    };
    auto has_option = [](std::string_view options, std::string_view wanted) {
        for (auto part : std::views::split(options, ','))
            if (std::string_view(part.begin(), std::ranges::distance(part)) == wanted) return true;
        return false;
    };
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(path, ec);
    const auto text = ec ? path.generic_string() : canonical.generic_string();
    std::ifstream in("/proc/self/mountinfo");
    if (!in) return std::unexpected(path.string() + ": cannot read the mount table (/proc/self/mountinfo)");
    std::string best;
    bool bestReadOnly = false;
    bool found = false;
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string_view> fields;
        const std::string_view view(line);
        for (auto part : std::views::split(view, ' '))
            if (!part.empty()) fields.emplace_back(&*part.begin(), std::ranges::distance(part));
        if (fields.size() < 7) continue;
        const auto dash = std::ranges::find(fields.begin() + 6, fields.end(), std::string_view("-"));
        if (dash == fields.end() || dash + 1 == fields.end()) continue;
        const std::string mount = unescape(fields[4]);
        const bool covers = text == mount || text.starts_with(mount == "/" ? "/" : mount + "/");
        if (!covers || (found && mount.size() < best.size())) continue;
        bool readOnly = has_option(fields[5], "ro");
        if (!readOnly && !has_option(fields[5], "rw")) {
            const auto super = dash + 3;
            readOnly = super != fields.end() && has_option(*super, "ro");
        }
        best = mount;
        bestReadOnly = readOnly;
        found = true;
    }
    if (!found) return std::unexpected(path.string() + ": no mount in the mount table covers it");
    return bestReadOnly;
}

}  // namespace luban::platform

namespace luban::platform_impl {

bool clone_file(const std::filesystem::path&, const std::filesystem::path&) { return false; }

}  // namespace luban::platform_impl

namespace luban::platform {

std::optional<FileOwnership> file_ownership(const std::filesystem::path&) { return std::nullopt; }

std::string kernel_release() {
    std::ifstream in("/proc/sys/kernel/osrelease");
    std::string line;
    if (!std::getline(in, line)) return {};
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

}  // namespace luban::platform

namespace luban::platform_impl {

// The image's C library keeps the environment set_env_variable writes.
std::vector<std::string> live_environment() {
    std::vector<std::string> out;
    for (char** e = environ; e && *e; ++e) out.emplace_back(*e);
    return out;
}

}  // namespace luban::platform_impl
