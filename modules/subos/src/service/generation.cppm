// A generation of a root (design 2026-12-31 D324 to D331): its view, and beside it the facts it was made from --
// the content table, the content owner's selection, and who made it of what. One name, `<subos>/root`, says which
// generation is in effect, and everything else is found by the number it leads to.
//
//   root -> root.gen/7        in effect
//   root.gen/7/               the view (luban.subos.rootfs), in the form every released program checks
//   root.gen/.7/              its facts: content.json, packages.json, origin.json, own.tsv
//   root.gen/.8-prepared/     a view made and never in effect, which no released program takes for a generation
//   root.gen/.files/          the files of the views that the SubOS's own directories held, by content
//   root.gen/kept.json        the numbers that are not collected
//   root.gen/own              the number whose own.tsv the SubOS's own directories are; `0` while they are changed
//
// The SubOS's own directories -- usr, lib, share, etc: links to its packages' files, and files their hooks wrote --
// are where the next generation is made. Outside a change they are those of the generation in effect (own.tsv).
export module luban.subos.service.generation;

import std;
import nlohmann.json;

export namespace luban::subos::service {

namespace fs = std::filesystem;

// What a generation is made of. `selection` and `origin` are the content owner's words, kept as they are given;
// `origin` holds `reason`, and may hold `asked_by`, and `of`: what the generation declares, which makes a difference of
// two generations as their content does.
struct Facts {
    nlohmann::json content;
    nlohmann::json selection;
    nlohmann::json origin = nlohmann::json::object();
    // More of the content owner's, each a file of this name beside the others: what its packages are, for a return
    // after they were removed. It makes no difference of two generations.
    std::map<std::string, nlohmann::json> beside {};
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

// To be called before the SubOS's own directories are changed: makes them those of the generation in effect where they
// are not -- an earlier change was interrupted, or was prepared and not taken -- and says they are being changed.
std::expected<void, std::string> begin_change(const fs::path& scope_dir);
// The same without a change to follow: after a generation that is prepared alone, and after a change given up.
std::expected<void, std::string> bring_back(const fs::path& scope_dir);
// Says that they are those of the generation in effect as they are: a change ended that made no generation.
std::expected<void, std::string> end_change(const fs::path& scope_dir);
// Whether they are, so that what lies beside them says what is in effect. True for a root whose generation an earlier
// program made, and for what is no root: there nothing else says it.
bool own_in_effect(const fs::path& scope_dir);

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
// One of the files `beside`; nothing where the generation has none.
std::optional<nlohmann::json> beside(const fs::path& scope_dir, int number, std::string_view name);
// The directory of a generation's facts, where its content owner keeps more of them than are given to `prepare`.
fs::path facts_dir(const fs::path& scope_dir, int number);
// The file of a generation's selection, for one who reads nothing else of it.
std::optional<fs::path> selection_of(const fs::path& scope_dir, int number);

}  // namespace luban::subos::service
