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
std::vector<std::uint8_t> forbid_user_namespaces() { return {}; }
std::size_t instruction_count(std::span<const std::uint8_t> program) { return program.size() / 8; }
bool install(std::span<const std::uint8_t>) { return false; }
int exec_listener() { return -1; }
std::optional<ExecNotice> next_exec(int) { return std::nullopt; }
bool complete_exec(int, std::uint64_t, bool) { return false; }
}  // namespace seccomp

namespace {
// A file or a tree copied over what is there, keeping whether each file may be started:
// mcpplibs.os's copy, the same in a native build and an ok image, whose C library keeps no
// mode and refuses to change one over an existing file. `follow`: a link is copied as what it
// leads to (into the tree, as the standard library's copy without copy_symlinks did); else it
// is made again (out of the tree: a link copied out is copied as a link).
std::expected<void, std::string> copy_over(const fs::path& from, const fs::path& to, bool follow) {
    std::error_code ec;
    const auto st = follow ? fs::status(from, ec) : fs::symlink_status(from, ec);
    const auto copied = fs::is_regular_file(st)
        ? mcpplibs::os::fs::copy_file(from, to)
        : mcpplibs::os::fs::copy_tree(from, to, {.follow_links = follow});
    if (!copied) return std::unexpected("copy failed: " + copied.error().message());
    return {};
}

// The first part of `rel`, short of its last component, that is a link or `..': the tree's own
// paths are taken without following a link at any level, as isolation_linux's walk takes them,
// so a link inside the tree that leads out of it refuses the copy instead of carrying it out.
// Empty where there is none.
fs::path off_the_tree(const fs::path& root, const fs::path& rel) {
    fs::path at = root, walked;
    for (const auto& part : rel.parent_path()) {
        if (part.empty() || part == ".") continue;
        walked /= part;
        if (part == "..") return walked;
        at /= part;
        std::error_code ec;
        if (fs::is_symlink(fs::symlink_status(at, ec))) return walked;
    }
    return {};
}

std::unexpected<std::string> refused(const fs::path& part) {
    return std::unexpected("copy refused: " + part.generic_string()
                           + " leads off the tree (a link or `..'), and a path inside is taken without one");
}
}  // namespace

std::expected<void, std::string> copy_into_beneath(const fs::path& src, const fs::path& root, const fs::path& rel) {
    std::error_code ec;
    // A file onto a directory of the tree's own, or onto a path that ends in `/`: into it, as cp
    // does and as isolation_linux's copy_into_beneath does. mcpplibs.os's copy replaces the name
    // it is given and never reads a directory there as "into"; a link at the destination is
    // replaced as a name.
    auto target = rel;
    if (!fs::is_directory(src, ec)) {
        if (!rel.has_filename()) target = rel.parent_path() / src.filename();
        else if (fs::is_directory(fs::symlink_status(root / rel, ec))) target = rel / src.filename();
    }
    if (const auto part = off_the_tree(root, target); !part.empty()) return refused(part);
    const auto to = root / target;
    fs::create_directories(to.parent_path(), ec);
    // The link itself goes first: Windows renames nothing onto a link to a directory, which is a
    // directory there, and the copy would be refused instead of replacing the name.
    if (fs::is_symlink(fs::symlink_status(to, ec))) fs::remove(to, ec);
    return copy_over(src, to, true);
}

std::expected<void, std::string> copy_out_of_beneath(const fs::path& root, const fs::path& rel, const fs::path& dst) {
    if (const auto part = off_the_tree(root, rel); !part.empty()) return refused(part);
    return copy_over(root / rel, dst, false);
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
