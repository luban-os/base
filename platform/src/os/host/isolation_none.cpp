// luban.platform:isolation where the Linux kernel's mechanisms are not (macOS, Windows, an image):
// the calls say they cannot, and copies stand in for the beneath-moves. The file's owner and the
// kernel's release are each target's own unit's. The manifest selects this unit for those targets.
module luban.platform;

import std;
import mcpplibs.os;

namespace luban::platform {

namespace fs = std::filesystem;

bool enter_private_network(unsigned, unsigned) { return false; }
bool userns_can_mount() { return false; }

namespace landlock {
int abi() { return 0; }
std::expected<void, std::string> restrict_writes(std::span<const fs::path>, bool) {
    return std::unexpected("Landlock is Linux-only");
}
}  // namespace landlock

namespace seccomp {
std::vector<std::uint8_t> block_terminal_injection() { return {}; }
std::size_t instruction_count(std::span<const std::uint8_t> program) { return program.size() / 8; }
bool install(std::span<const std::uint8_t>) { return false; }
int exec_listener() { return -1; }
std::optional<ExecNotice> next_exec(int) { return std::nullopt; }
bool complete_exec(int, std::uint64_t, bool) { return false; }
}  // namespace seccomp

namespace {

// A volume without mode words (an image's) does not carry the execute property through copy:
// restore it from the source after the copy.
void keep_executable(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(from, ec))) return;
    if (fs::is_regular_file(from, ec)) {
        if (file_is_executable(from)) (void)set_file_executable(to, true);
        return;
    }
    if (!fs::is_directory(from, ec)) return;
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec);
         !ec && it != std::default_sentinel; it.increment(ec)) {
        std::error_code sec;
        if (it->is_symlink(sec) || !it->is_regular_file(sec)) continue;
        const auto relative = it->path().lexically_relative(from);
        if (relative.empty() || relative.is_absolute()) continue;
        if (file_is_executable(it->path())) (void)set_file_executable(to / relative, true);
    }
}

}  // namespace

std::expected<void, std::string> copy_into_beneath(const fs::path& src, const fs::path& root, const fs::path& rel) {
    std::error_code ec;
    auto to = root / rel;
    if (fs::is_directory(to, ec) && !fs::is_directory(src, ec)) to /= src.filename();
    fs::create_directories(to.parent_path(), ec);
    fs::copy(src, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) return std::unexpected("copy failed: " + ec.message());
    keep_executable(src, to);
    return {};
}

std::expected<void, std::string> copy_out_of_beneath(const fs::path& root, const fs::path& rel, const fs::path& dst) {
    std::error_code ec;
    fs::copy(root / rel, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing
                                  | fs::copy_options::copy_symlinks, ec);
    if (ec) return std::unexpected("copy failed: " + ec.message());
    keep_executable(root / rel, dst);
    return {};
}

bool mount_kernel_fs(std::string_view, const fs::path&) { return false; }
bool mount_tmpfs(const fs::path&, unsigned, bool) { return false; }
bool remount_root_rw() { return false; }
bool is_pid1() { return false; }
bool hold_across_exec(const fs::path&) { return false; }
bool mount_9p(std::string_view, const fs::path&, bool) { return false; }
bool mount_virtiofs(std::string_view, const fs::path&, bool) { return false; }
bool move_mount(const fs::path&, const fs::path&) { return false; }
bool bind_mount(const fs::path&, const fs::path&) { return false; }
bool switch_root(const fs::path&) { return false; }
bool own_by_root(const fs::path&, unsigned) { return false; }
void power_off() { std::exit(0); }
bool set_hostname(std::string_view) { return false; }

}  // namespace luban::platform
