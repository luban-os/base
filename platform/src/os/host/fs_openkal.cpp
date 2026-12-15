// An image's side of fs_caps (fs/fs_caps.cppm), from mcpplibs.os alone: what openkal states of a
// volume, and nothing of one system's. The manifest selects this unit for the openkal targets.
module luban.platform;
import :fs_caps;
import std;
import mcpplibs.os;

namespace luban::platform_impl {

namespace {
namespace os = mcpplibs::os;
constexpr int kFailed = 1;        // the operation was refused
constexpr int kUnsupported = 2;   // the volume, or openkal, has no such operation
}  // namespace

// The volume's own rename without replacement: the probe measures what this volume does, including
// a volume that answers the capability yet refuses the flag (NFSv3).
int rename_no_replace_native(const std::filesystem::path& from, const std::filesystem::path& to) {
    auto renamed = os::fs::rename(from, to, false);
    if (renamed) return 0;
    return renamed.error().code == os::errc::not_supported ? kUnsupported : kFailed;
}

// An atomic exchange is not one of openkal's guarantees; the caller's fallback applies.
int exchange_native(const std::filesystem::path&, const std::filesystem::path&) { return kUnsupported; }

bool unsupported(int error) { return error == kUnsupported; }

std::uint64_t device_of(const std::filesystem::path& dir) {
    auto id = os::fs::identity_of(dir);
    return id ? id->volume : 0;
}

// The mount table's name for the mount holding `dir` (the longest mount point that is its prefix),
// as fs_caps.cppm reads one on Linux; the volume's own answer when the table has none.
std::string filesystem_type(const std::filesystem::path& dir) {
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(dir, ec);
    const auto text = ec ? dir.generic_string() : canonical.generic_string();
    std::ifstream in("/proc/self/mountinfo");
    std::string best;
    std::string bestType;
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string_view> fields;
        const std::string_view view(line);
        for (auto part : std::views::split(view, ' '))
            if (!part.empty()) fields.emplace_back(&*part.begin(), std::ranges::distance(part));
        if (fields.size() < 7) continue;
        const auto dash = std::ranges::find(fields.begin() + 6, fields.end(), std::string_view("-"));
        if (dash == fields.end() || dash + 1 == fields.end()) continue;
        const std::string mount(fields[4]);
        const bool covers = text == mount || text.starts_with(mount == "/" ? "/" : mount + "/");
        if (covers && mount.size() >= best.size()) {
            best = mount;
            bestType = std::string(*(dash + 1));
        }
    }
    if (!bestType.empty()) return bestType;
    return os::fs::volume_type(dir);
}

bool remote(const std::filesystem::path&, std::string_view type) { return luban::platform::remote_type(type); }

bool owner_only_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_directory(std::filesystem::symlink_status(dir, ec))
        && os::fs::owner_of(dir) == os::fs::owner::this_user;
}

std::vector<std::filesystem::path> runtime_dirs() {
    if (auto dir = os::dirs::runtime(); dir && !dir->empty()) return {*dir / "xlings"};
    return {os::dirs::temp() / "xlings"};
}

}  // namespace luban::platform_impl
