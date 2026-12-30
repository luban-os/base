// A root presented in process (opensubos §6.2; design 2026-12-14 D94): the front end that changed an
// instance's content writes the next generation of its content table and calls this, which makes it
// the root -- /usr's generation committed from the table's links, the tree laid out, /etc and its
// users filled, the library cache refreshed through the table's view -- or fails and leaves the
// previous generation as it was. No program is started: the root's format is this subsystem's, and
// the same module is linked by every program that changes an instance's content.
export module luban.subos.service.present;

import std;
import nlohmann.json;

export namespace luban::subos::service {

namespace fs = std::filesystem;

struct Presented {
    int generation{0};          // the root's /usr generation now
    bool changed{false};
    std::size_t conflicts{0};   // names two claimants wanted
};

// Presents `table` (a content table of schema 1, whose `generation` is its number) as the root of
// `scope_dir`, an instance directory <home>/subos/<name>. An instance that is not a root has nothing
// of it to present: no generation, no change.
std::expected<Presented, std::string> present_root(const fs::path& scope_dir, const nlohmann::json& table);

// A content table (opensubos chapter 3) that can be presented, or everything about it that cannot:
// asked before anything is written, so a table of another shape changes nothing.
std::expected<void, std::string> check_content_table(const nlohmann::json& table);

// A content table read from `file`: of a schema this subsystem reads, or why not.
std::expected<nlohmann::json, std::string> read_content_table(const fs::path& file);

// The library cache of a root of glibc (one that has ldconfig), written from what the table's view
// makes visible there. Derived state (opensubos 3.4): asked again at any time, it is made what the
// generation in effect says, and a cache that says it already is left as it is.
std::expected<void, std::string> refresh_library_cache(const fs::path& home, std::string_view name,
                                                       const fs::path& tree, const nlohmann::json& table);

}  // namespace luban::subos::service
