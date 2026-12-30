export module luban.subos.library_cache;

import std;
import luban.platform.root_mount;

// The cache a root's loader finds its libraries in, /etc/ld.so.cache, written by this program.
//
// It is derived state of the root's content (opensubos 3.4), and a file: which library has which
// name, of which processor, at which path. It was made by starting the root's own ldconfig inside
// the root, which needs a program that can enter it (bwrap) and a /usr that is mounted: a system
// could not be made where neither is, and nothing else of a presentation starts a program. The
// format is glibc's `glibc-ld.so.cache1.1` (elf/cache.c, sysdeps/generic/dl-cache.h), the one every
// loader since 2.2 reads.
export namespace luban::subos::library_cache {

namespace fs = std::filesystem;
using Binding = luban::platform::root_mount::Binding;

// A root's paths as this program reaches them: the root's own tree, its /usr (a generation's,
// mounted only when the root runs) and the directories its view binds in. A path named here is one
// inside the root.
class Sight {
public:
    Sight(fs::path root, fs::path usr, std::span<const Binding> bindings = {});

    // Where `inside` lies for this program; no link is followed.
    fs::path outside(const fs::path& inside) const;
    // `inside` with every link along it followed as the root's programs follow it, absolute targets
    // from the root; nothing where it leads nowhere.
    std::optional<fs::path> real(const fs::path& inside);

private:
    std::optional<fs::path> follow(const fs::path& inside, int links);
    std::vector<Binding> bindings_;           // the longest destination first
    std::map<fs::path, std::optional<fs::path>> directories_;
};

// The directories `conf` (a path inside the root) names, in its order, with what it includes.
std::vector<fs::path> configured(const Sight& root, const fs::path& conf = "/etc/ld.so.conf");

// A library the loader can find: the name it is asked by, its path in the root, its processor as
// the cache states it, and the glibc-hwcaps directory it is in (empty for one of the baseline).
struct Entry {
    std::string name;
    std::string path;
    std::uint32_t flags{0};
    std::string hwcaps;
    bool operator==(const Entry&) const = default;
};

// The libraries of /usr/lib, /usr/lib64 and the configured directories, in the cache's order: of
// two with one name and one processor, the one of the earlier directory is first, and the first is
// the one a loader takes.
std::vector<Entry> entries(Sight& root);

// The cache file that holds `entries`.
std::string encode(std::span<const Entry> entries);

// The cache of a root, made what its content says: true when the root has one now. A root without
// ldconfig has no glibc and needs none (false). A cache this subsystem did not write is an error and
// is left alone; a write-ahead digest record proves which ones it wrote.
std::expected<bool, std::string> refresh(const fs::path& root, const fs::path& usr,
                                         std::span<const Binding> bindings = {});

// The cache of a view that is not in effect: its bytes, or nothing for a root without ldconfig. `usr` is the view's.
std::expected<std::optional<std::string>, std::string> of_view(const fs::path& root, const fs::path& usr,
                                                               std::span<const Binding> bindings = {});
// The place of the cache in a view, and the root's /etc/ld.so.cache led to it: a root that runs reads the cache of the
// generation it was started with. A cache that is a file there is replaced, whoever's `ldconfig` wrote it: it is
// derived. Anything else of that name is an error and stays.
inline constexpr std::string_view kInView = "usr/lib/ld.so.cache";
std::expected<void, std::string> lead_to_view(const fs::path& etc);

}  // namespace luban::subos::library_cache
