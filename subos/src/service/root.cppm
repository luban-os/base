// The verbs of a root (a `rootfs` instance; design 2026-12-14 D91, D95): its generations, its
// rollback, the machine's boot entries and the self-check of the system a program runs in. The
// package manager's part of a rollback is the port's: the root's /usr is this subsystem's, the
// packages it was presented from are the content owner's.
export module luban.subos.service.root;

import std;
import nlohmann.json;
import luban.subos.service.content;

export namespace luban::subos::service::root {

namespace fs = std::filesystem;

// The root generations of an instance directory, oldest first, as rows: generation, current,
// created, reason, links.
nlohmann::json generations(const fs::path& scope_dir);

struct RolledBack { int from{0}; int to{0}; };

// A root back to generation `to` (the one before the current, when none): its /usr switched, its
// packages restored through `content`, its library cache refreshed. Run where the instance lives
// (its domain's namespace, when it has one). The previous generation stays current when a step
// fails.
std::expected<RolledBack, std::string> rollback(const fs::path& scope_dir, std::optional<int> to,
                                                ContentPort& content);

// The machine's boot entries (the home's boot.json): listed with no name; with one, it becomes the
// default, the fallback or the next boot's (once), or -- `now` -- user space is handed to it at once
// where the running machine's init can restart into stage-0. `mark_good` confirms this boot.
struct Boot {
    std::string name;
    bool once{false}, fallback{false}, now{false}, mark_good{false};
};
std::expected<nlohmann::json, std::string> boot(const fs::path& home, const Boot& request);

// The self-check of the system this program runs in (design 2026-10-16 L §11), its items as
// luban.subos.root_check reports them; `index_readable` is whether its package index can be read.
struct CheckResult { nlohmann::json report; bool ok{false}; std::vector<std::string> lines; };
std::expected<CheckResult, std::string> check_here(bool fast, bool index_readable);

}  // namespace luban::subos::service::root
