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


}  // namespace

namespace {
// A file or a tree copied over what is there, links made again, keeping whether each file may
// be started: mcpplibs.os's copy, the same in a native build and an ok image, whose C library
// keeps no mode and refuses to change one over an existing file.
std::expected<void, std::string> copy_over(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    const auto copied = fs::is_directory(from, ec) ? mcpplibs::os::fs::copy_tree(from, to)
                                                   : mcpplibs::os::fs::copy_file(from, to);
    if (!copied) return std::unexpected("copy failed: " + copied.error().message());
    return {};
}
}  // namespace

std::expected<void, std::string> copy_into_beneath(const fs::path& src, const fs::path& root, const fs::path& rel) {
    std::error_code ec;
    auto to = root / rel;
    // A file onto a directory of the instance's own, or onto a path that ends in `/`: into it,
    // as cp does and as isolation_linux's copy_into_beneath does. mcpplibs.os's copy replaces
    // the name it is given and never reads a directory there as "into".
    if (!fs::is_directory(src, ec)) {
        if (!rel.has_filename()) to = root / rel.parent_path() / src.filename();
        else if (fs::is_directory(to, ec)) to /= src.filename();
    }
    fs::create_directories(to.parent_path(), ec);
    return copy_over(src, to);
}

std::expected<void, std::string> copy_out_of_beneath(const fs::path& root, const fs::path& rel, const fs::path& dst) {
    return copy_over(root / rel, dst);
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
