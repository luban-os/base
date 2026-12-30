export module luban.subos.places;

import std;
import luban.subos.spec;

// A sandbox's mounts as the places of luban.subos-core: directories, each found at a path (design
// 2026-12-30-host-independence D312). openkal gives a started program directories by handle, and
// what a mount says of a single file, an empty directory or a mount point is said here by
// directories of this start's own, made beneath `own`: the root everything else is found in, and
// one for each empty place. Nothing is started, and nothing of the host's is written but a mount point
// beneath a directory that may be written, as bwrap makes one.
export namespace luban::subos::places {

namespace fs = std::filesystem;

struct Place {
    std::string at;            // where it is found
    fs::path from;             // the directory there
    bool write { false };
    bool operator==(const Place&) const = default;
};

// The places `mounts` come to, the root `/` first; or the mount that has no form as one, and why. A
// file is there as it was when this was asked, unless it may be written: then it is the host's own, and
// nothing that lies beside it is there. `own` is an empty directory of the caller's, gone with the start,
// and in no place that may be written: what is only read by its place could be written by that one.
std::expected<std::vector<Place>, std::string> lay_out(std::span<const spec::MountOp> mounts, const fs::path& own);

// `path` as a start names it: where one of the links made above stands at it, the place that link leads to. A
// program in the environment follows the link; whoever starts one reads the directories from outside.
std::string named_in(std::span<const Place> places, std::string_view path);

}  // namespace luban::subos::places
