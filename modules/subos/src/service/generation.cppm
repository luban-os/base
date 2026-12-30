// A generation of a root (design 2026-12-31 D324 to D331): its view, and beside it the facts it was made from --
// the content table, the content owner's selection, and who made it of what. One name, `<subos>/root`, says which
// generation is in effect, and everything else is found by the number it leads to.
//
//   root -> root.gen/7        in effect
//   root.gen/7/               the view (luban.subos.rootfs), in the form every released program checks
//   root.gen/.7/              its facts: content.json, packages.json, origin.json
//   root.gen/.8-prepared/     a view made and never in effect, which no released program takes for a generation
//   root.gen/.files/          the files of the views that the SubOS's own directories held, by content
//   root.gen/kept.json        the numbers that are not collected
export module luban.subos.service.generation;

import std;
import nlohmann.json;

export namespace luban::subos::service {

namespace fs = std::filesystem;

// What a generation is made of. `selection` and `origin` are the content owner's words, kept as they are given;
// `origin` holds `reason`, and may hold `asked_by` and what the generation declares.
struct Facts {
    nlohmann::json content;
    nlohmann::json selection;
    nlohmann::json origin = nlohmann::json::object();
};

struct Prepared {
    int  number { 0 };          // 0: the instance is not a root
    int  base { 0 };            // what was in effect when it was made; 0: nothing
    bool changed { false };     // false: it is the one in effect, whose view and facts are the same
    std::size_t conflicts { 0 };
    fs::path usr;               // its /usr, for whoever tries it
};

// Makes the next generation of the root at `scope_dir` from `facts`, and leaves the one in effect as it is.
// What is not whole of an earlier attempt goes first.
std::expected<Prepared, std::string> prepare(const fs::path& scope_dir, Facts facts);

struct Refusal {
    enum class Why { Moved, Absent, InEffect, Kept, Broken };
    Why why { Why::Broken };
    int expected { 0 }, current { 0 };
    std::string text;
};

struct Taken { int number { 0 }; int previous { 0 }; };

// Puts `number` in effect where `expected` is: one rename. An earlier generation is taken the same way.
// The rest -- the tree's /etc, the machine's mount -- follows from it and is done again by `settle`
// where it was interrupted.
std::expected<Taken, Refusal> take(const fs::path& scope_dir, int number, int expected);
std::expected<void, std::string> settle(const fs::path& scope_dir);

std::expected<void, Refusal> drop(const fs::path& scope_dir, int number);
std::expected<void, Refusal> keep(const fs::path& scope_dir, int number, bool kept);

// Removes the oldest beyond `rootfs::kKeepGenerations` that nothing holds, and answers their numbers. Not for an
// instance whose owner enters it: it alone knows what still runs in one.
std::vector<int> collect(const fs::path& scope_dir);

struct Generation {
    enum class State { Prepared, Current, Earlier };
    int number { 0 }, base { 0 };
    State state { State::Earlier };
    bool kept { false };
    std::size_t links { 0 };
    std::string created, reason, asked_by;
};
struct Generations {
    int current { 0 };
    int previous { 0 };         // what the one in effect was made from, which a return leads to; 0: nothing
    std::vector<Generation> all;
};
Generations generations_of(const fs::path& scope_dir);
std::string_view word(Generation::State state);

// The facts of generation `number`; nothing for one that an earlier program made, whose facts are where it kept them.
std::optional<Facts> facts_of(const fs::path& scope_dir, int number);
// The file of a generation's selection, for one who reads nothing else of it.
std::optional<fs::path> selection_of(const fs::path& scope_dir, int number);

}  // namespace luban::subos::service
