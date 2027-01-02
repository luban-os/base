module luban.git;

import std;
import mcpplibs.mwrap.libgit2;
import mcpplibs.os;
import mcpplibs.os.fs;

namespace luban::git {

namespace fs = std::filesystem;
using namespace mcpplibs::mwrap::libgit2::macros;

namespace {

// On Windows itself libgit2 is built over WinHTTP, which takes no sockets of ours and waits for a silent server without
// bound: an address is the machine's git's there. In an image, which is what a release is, the sockets are ours on
// every system.
constexpr bool kOwnSockets = !mcpplibs::os::is_windows;

thread_local Operation* current_ = nullptr;

// ─── libgit2's objects and errors ──────────────────────────

template<auto Free>
struct Release {
    void operator()(auto* p) const { Free(p); }
};
template<typename T, auto Free>
using Owned = std::unique_ptr<T, Release<Free>>;

using Repository = Owned<git_repository, git_repository_free>;
using Remote     = Owned<git_remote, git_remote_free>;
using Object     = Owned<git_object, git_object_free>;
using Reference  = Owned<git_reference, git_reference_free>;
using Config     = Owned<git_config, git_config_free>;

// `T` as a function of libgit2 gives it through its first argument; empty when it fails.
template<typename Handle>
Handle taken_(auto&& call) {
    typename Handle::pointer raw = nullptr;
    return call(&raw) == 0 ? Handle(raw) : Handle();
}

// The machine's git answers a missing repository, and one it may not name, with 401 or 404.
Failure of_status_(std::string_view message) {
    const auto at = message.find("status code: ");
    if (at == std::string_view::npos) return Failure::Network;
    return message.substr(at + 13).starts_with('4') ? Failure::Refused : Failure::Network;
}

// Why the last call of libgit2 failed: what a connection or the caller ended it for, else its own words.
std::unexpected<Error> failed_(int code, std::string_view doing) {
    if (auto* op = Operation::current()) {
        if (op->options.stop.stop_requested()) return std::unexpected(Error{Failure::Cancelled, "cancelled"});
        if (op->ended) return std::unexpected(*op->ended);
    }
    const auto* last = git_error_last();
    const std::string words = last != nullptr && last->message != nullptr ? last->message : "no reason given";
    const auto because = [&](Failure kind) { return std::unexpected(Error{kind, std::format("{}: {}", doing, words)}); };
    if (code == GIT_EAUTH) return std::unexpected(Error{Failure::Refused, std::format("{}: there is no such repository, or it asks for a login", doing)});
    if (code == GIT_ENOTFOUND || code == GIT_EAMBIGUOUS || code == GIT_EINVALIDSPEC) return because(Failure::Missing);
    if (code == GIT_ECERTIFICATE) return because(Failure::Untrusted);
    if (last != nullptr && last->klass == GIT_ERROR_HTTP) return because(of_status_(words));
    if (last != nullptr && (last->klass == GIT_ERROR_NET || last->klass == GIT_ERROR_SSL)) return because(Failure::Network);
    return because(Failure::Local);
}

std::string hex_(const git_oid& id) {
    std::array<char, GIT_OID_SHA1_HEXSIZE + 1> text{};
    git_oid_tostr(text.data(), text.size(), &id);
    return text.data();
}

bool is_commit_(std::string_view s) {
    return s.size() == GIT_OID_SHA1_HEXSIZE && std::ranges::all_of(s, [](unsigned char c) { return std::isxdigit(c) != 0; });
}

// An image on Windows is a POSIX program to libgit2, while its paths, and the person's configuration, are Windows'.
bool on_windows_() { return mcpplibs::os::host() == mcpplibs::os::platform::windows; }
bool in_image_on_windows_() { return !mcpplibs::os::is_windows && on_windows_(); }

// A path as libgit2 takes one, on every system: UTF-8, with `/`.
std::string spelled_(const fs::path& path) {
    const auto text = path.generic_u8string();
    std::string out(text.begin(), text.end());
    if (in_image_on_windows_()) std::ranges::replace(out, '\\', '/');
    return out;
}

fs::path path_(std::string_view utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

bool is_local_(std::string_view url) {
    if (url.starts_with("file://")) return true;
    std::error_code ec;
    return !url.contains("://") && fs::is_directory(path_(url), ec);
}

void start_() {
    static const int once = [] {
        git_libgit2_init();
        // It runs no hook and no filter of a repository, so whose directory it is does not matter.
        git_libgit2_opts(GIT_OPT_SET_OWNER_VALIDATION, 0);
        // It does not look for git's files itself (`files_of_git_`): it knows none of the variables that name them, and to an
        // image on Windows a stated HOME, `C:\Users\me`, is the search path of `C` and `\Users\me`.
        for (const auto level : {GIT_CONFIG_LEVEL_PROGRAMDATA, GIT_CONFIG_LEVEL_SYSTEM, GIT_CONFIG_LEVEL_XDG, GIT_CONFIG_LEVEL_GLOBAL})
            git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, level, "");
        if constexpr (kOwnSockets) use_own_sockets();
        return 0;
    }();
    (void)once;
}

// ─── The machine's git configuration ───────────────────────

std::optional<std::string> stated_(const std::string& name) {
    const char* value = std::getenv(name.c_str());
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
}

// Git's own files, by git's rules. One that a variable names takes the place of its level's, also where there is no such
// file: `/dev/null` is how a program asks for none. HOME is what Git Bash states too; Windows states USERPROFILE.
std::vector<std::pair<git_config_level_t, std::string>> files_of_git_() {
    std::vector<std::pair<git_config_level_t, std::string>> files;
    const auto add = [&](git_config_level_t level, const fs::path& file) {
        std::error_code ec;
        if (fs::is_regular_file(file, ec)) files.emplace_back(level, spelled_(file));
    };
    const auto beneath = [&](git_config_level_t level, const std::string& root, std::string_view file) { if (!root.empty()) add(level, path_(root) / file); };

    if (const auto named = stated_("GIT_CONFIG_GLOBAL")) {
        add(GIT_CONFIG_LEVEL_GLOBAL, path_(*named));
    } else {
        auto home = stated_("HOME").value_or("");
        if (home.empty() && on_windows_()) home = stated_("USERPROFILE").value_or("");
        beneath(GIT_CONFIG_LEVEL_GLOBAL, home, ".gitconfig");
        if (const auto configs = stated_("XDG_CONFIG_HOME"); configs && !configs->empty()) beneath(GIT_CONFIG_LEVEL_XDG, *configs, "git/config");
        else beneath(GIT_CONFIG_LEVEL_XDG, home, ".config/git/config");
    }
    const auto no_system = stated_("GIT_CONFIG_NOSYSTEM").value_or("");
    if (std::ranges::contains(std::array<std::string_view, 4>{"1", "true", "yes", "on"}, no_system)) return files;
    if (const auto named = stated_("GIT_CONFIG_SYSTEM")) add(GIT_CONFIG_LEVEL_SYSTEM, path_(*named));
    else if (on_windows_()) beneath(GIT_CONFIG_LEVEL_SYSTEM, stated_("ProgramFiles").value_or(""), "Git/etc/gitconfig");
    else add(GIT_CONFIG_LEVEL_SYSTEM, "/etc/gitconfig");
    return files;
}

// What the environment states key by key (GIT_CONFIG_COUNT, _KEY_<n>, _VALUE_<n>), as a file of git's says it.
std::string stated_pairs_() {
    std::string text;
    std::size_t count = 0;
    const auto said = stated_("GIT_CONFIG_COUNT").value_or("");
    if (std::from_chars(said.data(), said.data() + said.size(), count).ec != std::errc{}) return text;
    const auto quoted = [](std::string_view s) {
        std::string out{'"'};
        for (const char c : s) {
            if (c == '"' || c == '\\') out += '\\';
            if (c == '\n') out += "\\n";
            else out += c;
        }
        return out + '"';
    };
    for (std::size_t i = 0; i < count; ++i) {
        const auto key = stated_(std::format("GIT_CONFIG_KEY_{}", i)), value = stated_(std::format("GIT_CONFIG_VALUE_{}", i));
        if (!key || !value) continue;
        const auto first = key->find('.'), last = key->rfind('.');
        if (first == std::string::npos || last + 1 == key->size()) continue;
        text += std::format("[{}{}]\n{} = {}\n", key->substr(0, first), first == last ? std::string{} : " " + quoted(key->substr(first + 1, last - first - 1)),
                            key->substr(last + 1), quoted(*value));
    }
    return text;
}

// With them, `config` is what the machine's git reads too, and nothing but the clone's own is written: a file that is
// added is else written to before it, and a person's `.gitconfig` would be given the clone's remote.
void complete_(git_config* config) {
    for (const auto& [level, file] : files_of_git_()) (void)git_config_add_file_ondisk(config, file.c_str(), level, nullptr, 0);
    git_config_backend* pairs = nullptr;
    if (const auto text = stated_pairs_(); !text.empty() && git_config_backend_from_string(&pairs, text.c_str(), text.size(), nullptr) == 0)
        (void)git_config_add_backend(config, pairs, GIT_CONFIG_LEVEL_APP, nullptr, 0);
    std::array own{GIT_CONFIG_LEVEL_LOCAL};
    (void)git_config_set_writeorder(config, own.data(), own.size());
}

Config machines_() {
    auto config = taken_<Config>([](git_config** out) { return git_config_open_default(out); });
    if (config) complete_(config.get());
    return config;
}

std::string text_in_(const Config& config, const char* key) {
    git_buf value{};
    std::string text;
    if (config && git_config_get_string_buf(&value, config.get(), key) == 0) text = value.ptr;
    git_buf_dispose(&value);
    return text;
}

std::string configured_(const char* key) { return text_in_(machines_(), key); }

// ─── A connection to a remote ──────────────────────────────

// The address as libgit2 reaches it: beneath a volume of Windows, the directory itself. Git takes `file://C:/a` for one,
// libgit2 for no address; and in an image `file:///C:/a%20b` is to it the directory `/C:/a b`, and `C:\a` one below here.
std::string reached_(std::string_view url) {
    if (!on_windows_() || !is_local_(url)) return std::string(url);
    if (!url.starts_with("file://")) return spelled_(path_(url));
    auto text = url.substr(7);
    if (text.starts_with("localhost/")) text.remove_prefix(9);
    if (text.starts_with('/')) text.remove_prefix(1);
    if (text.size() < 2 || text[1] != ':') return std::string(url);
    std::string plain;
    for (std::size_t i = 0; i < text.size(); ++i) {
        unsigned byte = 0;
        const bool escaped = text[i] == '%' && i + 2 < text.size() && std::from_chars(&text[i + 1], &text[i + 3], byte, 16).ptr == &text[i + 3];
        plain += escaped ? static_cast<char>(byte) : text[i];
        if (escaped) i += 2;
    }
    return plain;
}

// `url.<base>.insteadOf`, of those that begin `url` the longest: what libgit2 does itself for a remote of a repository.
std::string rewritten_(std::string_view url) {
    struct Rule { std::string_view url; std::string base; std::size_t length { 0 }; } rule{url, {}};
    const auto config = machines_();
    if (config) git_config_foreach_match(config.get(), "^url\\..*\\.insteadof$", [](const git_config_entry* entry, void* payload) {
        auto& rule = *static_cast<Rule*>(payload);
        const std::string_view name(entry->name), from(entry->value);
        if (from.size() <= rule.length || !rule.url.starts_with(from)) return 0;
        rule.length = from.size();
        rule.base = name.substr(4, name.size() - 4 - std::string_view(".insteadof").size());
        return 0;
    }, &rule);
    return rule.base + std::string(url.substr(rule.length));
}

// `remote` asked at the address it is reached at; the one it is recorded with stays.
Remote reachable_(Remote remote) {
    if (!remote) return remote;
    const std::string stated = git_remote_url(remote.get()), at = reached_(stated);
    if (at != stated) git_remote_set_instance_url(remote.get(), at.c_str());
    return remote;
}

int transferred_(const git_indexer_progress* stats, void*) {
    const auto& options = Operation::current()->options;
    if (options.stop.stop_requested()) return GIT_EUSER;
    if (options.progress) options.progress({.objects = stats->received_objects, .total = stats->total_objects, .bytes = stats->received_bytes});
    return 0;
}

Result<void> connect_(git_remote* remote) {
    git_remote_connect_options options = GIT_REMOTE_CONNECT_OPTIONS_INIT;
    options.callbacks.transfer_progress = transferred_;
    if (const int rc = git_remote_connect_ext(remote, GIT_DIRECTION_FETCH, &options); rc != 0) return failed_(rc, git_remote_url(remote));
    return {};
}

// `refspecs`, on the connection the remote has. `depth` 1 is the commits alone, 0 all that leads to them.
Result<void> fetch_(git_remote* remote, std::span<const std::string> refspecs, int depth, bool tags) {
    std::vector<char*> raw;
    for (const auto& r : refspecs) raw.push_back(const_cast<char*>(r.c_str()));
    const git_strarray specs{raw.data(), raw.size()};
    git_fetch_options options = GIT_FETCH_OPTIONS_INIT;
    options.callbacks.transfer_progress = transferred_;
    options.depth = is_local_(git_remote_url(remote)) ? 0 : depth;   // a directory has nothing to spare a transfer
    options.download_tags = tags ? GIT_REMOTE_DOWNLOAD_TAGS_ALL : GIT_REMOTE_DOWNLOAD_TAGS_NONE;
    if (const int rc = git_remote_fetch(remote, &specs, &options, nullptr); rc != 0) return failed_(rc, git_remote_url(remote));
    return {};
}

struct Announced { std::string name, commit; };   // refs/heads/main, and where it is

Result<std::vector<Announced>> announced_(git_remote* remote) {
    const git_remote_head** heads = nullptr;
    std::size_t count = 0;
    if (const int rc = git_remote_ls(&heads, &count, remote); rc != 0) return failed_(rc, git_remote_url(remote));
    std::vector<Announced> out;
    for (const auto* head : std::span(heads, count)) out.push_back({head->name, hex_(head->oid)});
    return out;
}

const Announced* find_(const std::vector<Announced>& refs, std::string_view name) {
    const auto it = std::ranges::find(refs, name, &Announced::name);
    return it == refs.end() ? nullptr : &*it;
}

Result<std::string> head_branch_(git_remote* remote, const std::vector<Announced>& refs) {
    constexpr std::string_view kHeads = "refs/heads/";
    git_buf name{};
    std::string branch;
    if (git_remote_default_branch(&name, remote) == 0 && std::string_view(name.ptr).starts_with(kHeads)) branch = std::string_view(name.ptr).substr(kHeads.size());
    git_buf_dispose(&name);
    for (const std::string_view usual : {"main", "master"})
        if (branch.empty() && find_(refs, std::format("refs/heads/{}", usual)) != nullptr) branch = usual;
    if (!branch.empty()) return branch;
    return std::unexpected(Error{Failure::Missing, std::format("{} announces no default branch and has neither `main` nor `master`", git_remote_url(remote))});
}

// Asks a remote that no directory is there for yet.
template<typename Ask>
auto asked_(std::string_view url, const Options& options, Ask&& ask) -> decltype(ask(std::declval<git_remote*>(), std::declval<const std::vector<Announced>&>())) {
    start_();
    Operation op(options);
    if (!serves(url)) return std::unexpected(Error{Failure::Unsupported, std::format("{} is no address this program reads by itself", url)});
    const auto remote = taken_<Remote>([&](git_remote** out) { return git_remote_create_detached(out, reached_(rewritten_(url)).c_str()); });
    if (!remote) return failed_(-1, url);
    if (auto up = connect_(remote.get()); !up) return std::unexpected(up.error());
    const auto refs = announced_(remote.get());
    if (!refs) return std::unexpected(refs.error());
    return ask(remote.get(), *refs);
}

// ─── What a clone fetches and where it ends ────────────────

struct Plan {
    std::vector<std::string> refspecs;
    int depth { 0 };
    bool tags { false };
    std::string branch;    // checked out as a branch that follows the remote's
    std::string at;        // else this, with a detached HEAD
};

Plan whole_(std::string at) { return {.refspecs = {"+refs/heads/*:refs/remotes/origin/*"}, .depth = 0, .tags = true, .branch = {}, .at = std::move(at)}; }

// A commit that a ref stands at is had through that ref, from every server; another one by its name, where the server
// gives one so.
std::string itself_(const std::string& commit, const std::vector<Announced>& refs) {
    const auto it = std::ranges::find_if(refs, [&](const Announced& r) { return r.commit == commit && !r.name.ends_with("^{}") && r.name != "HEAD"; });
    return it != refs.end() ? std::format("+{}:refs/luban/wanted", it->name) : commit;
}

Result<Plan> planned_(const Wanted& wanted, git_remote* remote, const std::vector<Announced>& refs) {
    std::string branch = wanted.at;
    if (wanted.at.empty()) {
        auto head = head_branch_(remote, refs);
        if (!head) return std::unexpected(head.error());
        branch = std::move(*head);
    }
    if (find_(refs, "refs/heads/" + branch) != nullptr) {
        auto plan = wanted.whole_history ? whole_({}) : Plan{.refspecs = {std::format("+refs/heads/{0}:refs/remotes/origin/{0}", branch)}, .depth = 1};
        plan.branch = std::move(branch);
        return plan;
    }
    if (wanted.whole_history) return whole_(wanted.at);
    if (const auto tag = "refs/tags/" + wanted.at; find_(refs, tag) != nullptr) return Plan{.refspecs = {std::format("+{0}:{0}", tag)}, .depth = 1, .at = tag};
    if (is_commit_(wanted.at)) return Plan{.refspecs = {itself_(wanted.at, refs)}, .depth = 1, .at = wanted.at};
    return whole_(wanted.at);   // an abbreviated commit, or `v1~2`: only the history tells
}

// ─── What is on disk ───────────────────────────────────────

Result<Object> commit_(git_repository* repo, const std::string& at) {
    auto object = taken_<Object>([&](git_object** out) { return git_revparse_single(out, repo, at.c_str()); });
    if (!object) object = taken_<Object>([&](git_object** out) { return git_revparse_single(out, repo, ("origin/" + at).c_str()); });
    if (!object) return std::unexpected(Error{Failure::Missing, std::format("the repository has no `{}`", at)});
    auto commit = taken_<Object>([&](git_object** out) { return git_object_peel(out, object.get(), GIT_OBJECT_COMMIT); });
    if (!commit) return failed_(-1, at);
    return commit;
}

Result<void> checked_out_(git_repository* repo, const git_object* commit, unsigned strategy) {
    git_checkout_options options = GIT_CHECKOUT_OPTIONS_INIT;
    options.checkout_strategy = strategy;
    if (const int rc = git_checkout_tree(repo, commit, &options); rc != 0) return failed_(rc, "checkout");
    return {};
}

// HEAD on a branch of its own that follows the remote's, as `git clone` leaves one.
Result<void> on_branch_(git_repository* repo, const std::string& branch, bool alone) {
    const auto commit = commit_(repo, "refs/remotes/origin/" + branch);
    if (!commit) return std::unexpected(commit.error());
    const auto name = "refs/heads/" + branch;
    const auto local = taken_<Reference>([&](git_reference** out) { return git_reference_create(out, repo, name.c_str(), git_object_id(commit->get()), 1, "clone"); });
    if (!local) return failed_(-1, name);
    (void)git_branch_set_upstream(local.get(), ("origin/" + branch).c_str());
    (void)taken_<Reference>([&](git_reference** out) { return git_reference_symbolic_create(out, repo, "refs/remotes/origin/HEAD", ("refs/remotes/origin/" + branch).c_str(), 1, "clone"); });
    if (alone) {
        const auto config = taken_<Config>([&](git_config** out) { return git_repository_config(out, repo); });
        if (config) git_config_set_string(config.get(), "remote.origin.fetch", std::format("+refs/heads/{0}:refs/remotes/origin/{0}", branch).c_str());
    }
    if (auto out = checked_out_(repo, commit->get(), GIT_CHECKOUT_FORCE); !out) return out;
    if (const int rc = git_repository_set_head(repo, name.c_str()); rc != 0) return failed_(rc, name);
    return {};
}

Result<void> detached_(git_repository* repo, const std::string& at) {
    const auto commit = commit_(repo, at);
    if (!commit) return std::unexpected(commit.error());
    if (auto out = checked_out_(repo, commit->get(), GIT_CHECKOUT_FORCE); !out) return out;
    if (const int rc = git_repository_set_head_detached(repo, git_object_id(commit->get())); rc != 0) return failed_(rc, at);
    return {};
}

// A submodule is a repository of its own, which the machine's configuration is not added to before it asks its remote: the
// address is the one it is reached at, and the one that is recorded stays.
int reach_remote_(git_remote* remote, int, void*) {
    const std::string stated = git_remote_url(remote), at = rewritten_(stated);
    return at == stated ? 0 : git_remote_set_instance_url(remote, at.c_str());
}

// On Windows the address decides before that what kind of a remote it is. It is taken from the clone's configuration,
// where `git_submodule_init` writes it.
void reach_submodule_(git_submodule* sm, const char* name) {
    const auto config = taken_<Config>([&](git_config** out) { return git_repository_config(out, git_submodule_owner(sm)); });
    if (!config || git_submodule_init(sm, 0) != 0) return;
    const auto key = std::format("submodule.{}.url", name);
    git_buf stated{};
    if (git_config_get_string_buf(&stated, config.get(), key.c_str()) == 0) git_config_set_string(config.get(), key.c_str(), reached_(rewritten_(stated.ptr)).c_str());
    git_buf_dispose(&stated);
}

// The submodules of a clone, and theirs, each at the commit the one above records.
Result<void> submodules_(git_repository* repo) {
    Result<void> result;
    const int rc = git_submodule_foreach(repo, [](git_submodule* sm, const char* name, void* payload) -> int {
        auto& result = *static_cast<Result<void>*>(payload);
        git_submodule_update_options options = GIT_SUBMODULE_UPDATE_OPTIONS_INIT;
        options.checkout_opts.checkout_strategy = GIT_CHECKOUT_FORCE;
        options.checkout_opts.disable_filters = 1;   // the bytes that were committed: `core.autocrlf` is stated in the clone's own configuration, which a submodule does not read
        options.fetch_opts.callbacks.transfer_progress = transferred_;
        if (on_windows_()) reach_submodule_(sm, name);
        else options.fetch_opts.callbacks.remote_ready = reach_remote_;
        if (const int updated = git_submodule_update(sm, 1, &options); updated != 0) {
            result = failed_(updated, std::format("submodule {}", name));
            return GIT_EUSER;
        }
        const auto inner = taken_<Repository>([&](git_repository** out) { return git_submodule_open(out, sm); });
        if (inner) result = submodules_(inner.get());
        return result ? 0 : GIT_EUSER;
    }, &result);
    if (!result) return result;
    if (rc != 0) return failed_(rc, "submodules");
    return {};
}

Repository completed_(Repository repo) {
    if (!repo) return repo;
    if (const auto config = taken_<Config>([&](git_config** out) { return git_repository_config(out, repo.get()); })) complete_(config.get());
    return repo;
}

Repository opened_(const fs::path& dir) {
    start_();
    return completed_(taken_<Repository>([&](git_repository** out) { return git_repository_open_ext(out, spelled_(dir).c_str(), GIT_REPOSITORY_OPEN_NO_SEARCH, nullptr); }));
}

Remote origin_(git_repository* repo) { return taken_<Remote>([&](git_remote** out) { return git_remote_lookup(out, repo, "origin"); }); }

Result<void> cloned_(const Wanted& wanted, const fs::path& dir, const Operation& op) {
    git_repository_init_options init = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    init.flags = GIT_REPOSITORY_INIT_MKPATH | GIT_REPOSITORY_INIT_NO_REINIT;
    const auto repo = completed_(taken_<Repository>([&](git_repository** out) { return git_repository_init_ext(out, spelled_(dir).c_str(), &init); }));
    if (!repo) return failed_(-1, spelled_(dir));
    // The bytes that were committed, whatever Git for Windows is set to.
    if (const auto config = taken_<Config>([&](git_config** out) { return git_repository_config(out, repo.get()); })) git_config_set_bool(config.get(), "core.autocrlf", 0);
    auto remote = reachable_(taken_<Remote>([&](git_remote** out) { return git_remote_create(out, repo.get(), "origin", wanted.url.c_str()); }));
    if (!remote) return failed_(-1, wanted.url);
    if (auto up = connect_(remote.get()); !up) return up;
    const auto refs = announced_(remote.get());
    if (!refs) return std::unexpected(refs.error());
    auto plan = planned_(wanted, remote.get(), *refs);
    if (!plan) return std::unexpected(plan.error());

    auto had = fetch_(remote.get(), plan->refspecs, plan->depth, plan->tags);
    // A server that gives no commit by its name gives it with the history it is in.
    if (!had && plan->depth != 0 && is_commit_(wanted.at) && had.error().kind != Failure::Cancelled) {
        *plan = whole_(wanted.at);
        remote = reachable_(origin_(repo.get()));
        const_cast<Operation&>(op).ended.reset();
        had = fetch_(remote.get(), plan->refspecs, plan->depth, plan->tags);
    }
    // And one no branch or tag holds any more is in no history that was fetched: a pull request's, whose branch went when
    // it was merged. Its own ref, or its name, still has it.
    if (had && plan->depth == 0 && is_commit_(wanted.at) && !commit_(repo.get(), wanted.at)) {
        remote = reachable_(origin_(repo.get()));
        const std::array only{itself_(wanted.at, *refs)};
        const auto found = fetch_(remote.get(), only, 0, false);
        const_cast<Operation&>(op).ended.reset();
        if (!found)
            return std::unexpected(found.error().kind == Failure::Cancelled ? found.error() : Error{Failure::Missing,
                std::format("no branch or tag of the repository holds the commit `{}`, and it is not given by its name ({})", wanted.at, found.error().message)});
    }
    if (!had) return had;
    auto done = plan->branch.empty() ? detached_(repo.get(), plan->at) : on_branch_(repo.get(), plan->branch, plan->depth != 0);
    return done && wanted.submodules ? submodules_(repo.get()) : done;
}

}  // namespace

// ─── Operation ─────────────────────────────────────────────

Operation::Operation(const Options& stated)
    : options(stated), proxy(configured_("http.proxy")), ca_file(stated.extra_ca_file.empty() ? configured_("http.sslCAInfo") : stated.extra_ca_file),
      outer_(std::exchange(current_, this)) {}

Operation::~Operation() { current_ = outer_; }

Operation* Operation::current() { return current_; }

// ─── The interface ─────────────────────────────────────────

bool serves(std::string_view url) { return is_local_(url) || (kOwnSockets && (url.starts_with("https://") || url.starts_with("http://"))); }

Result<std::string> default_branch(std::string_view url, const Options& options) {
    return asked_(url, options, [](git_remote* remote, const std::vector<Announced>& refs) { return head_branch_(remote, refs); });
}

Result<std::string> branch_tip(std::string_view url, std::string_view branch, const Options& options) {
    return asked_(url, options, [&](git_remote*, const std::vector<Announced>& refs) -> Result<std::string> {
        if (const auto* ref = find_(refs, std::format("refs/heads/{}", branch))) return ref->commit;
        return std::unexpected(Error{Failure::Missing, std::format("{} has no branch `{}`", url, branch)});
    });
}

Result<void> clone(const Wanted& wanted, const fs::path& dir, const Options& options) {
    start_();
    const Operation op(options);
    if (!serves(wanted.url)) return std::unexpected(Error{Failure::Unsupported, std::format("{} is no address this program reads by itself", wanted.url)});
    std::error_code ec;
    if (fs::exists(dir, ec)) return std::unexpected(Error{Failure::Local, std::format("{} exists already", spelled_(dir))});
    auto done = cloned_(wanted, dir, op);
    if (!done) (void)mcpplibs::os::fs::remove_tree(dir);   // Git's objects are read-only files, which Windows removes only so
    return done;
}

Result<std::string> update(const fs::path& dir, std::string_view url, const Options& options) {
    const auto repo = opened_(dir);
    const Operation op(options);
    if (!serves(url)) return std::unexpected(Error{Failure::Unsupported, std::format("{} is no address this program reads by itself", url)});
    if (!repo) return failed_(-1, spelled_(dir));
    if (const int rc = git_remote_set_url(repo.get(), "origin", std::string(url).c_str()); rc != 0) return failed_(rc, "origin");
    const auto remote = reachable_(origin_(repo.get()));
    if (!remote) return failed_(-1, "origin");
    if (auto up = connect_(remote.get()); !up) return std::unexpected(up.error());
    const auto refs = announced_(remote.get());
    if (!refs) return std::unexpected(refs.error());
    const auto branch = head_branch_(remote.get(), *refs);
    if (!branch) return std::unexpected(branch.error());
    const auto* tip = find_(*refs, "refs/heads/" + *branch);
    if (tip == nullptr) return std::unexpected(Error{Failure::Missing, std::format("{} has no branch `{}`", url, *branch)});
    if (head_commit(dir) == tip->commit) return tip->commit;

    const std::array spec{std::format("+refs/heads/{0}:refs/remotes/origin/{0}", *branch)};
    if (auto had = fetch_(remote.get(), spec, git_repository_is_shallow(repo.get()) == 1 ? 1 : 0, false); !had) return std::unexpected(had.error());
    const auto commit = commit_(repo.get(), tip->commit);
    if (!commit) return std::unexpected(commit.error());
    // What was changed here and the commit leaves alone stays; else the commit's files are taken.
    const bool gentle = checked_out_(repo.get(), commit->get(), GIT_CHECKOUT_SAFE).has_value();
    if (const int rc = git_reset(repo.get(), commit->get(), gentle ? GIT_RESET_SOFT : GIT_RESET_HARD, nullptr); rc != 0) return failed_(rc, spelled_(dir));
    return tip->commit;
}

std::string head_commit(const fs::path& dir) {
    const auto repo = opened_(dir);
    git_oid id{};
    return repo && git_reference_name_to_id(&id, repo.get(), "HEAD") == 0 ? hex_(id) : std::string();
}

// As it is recorded: the remote's own says where it is reached, by the rules of the configuration.
std::string origin_url(const fs::path& dir) {
    const auto repo = opened_(dir);
    if (!repo) return {};
    return text_in_(taken_<Config>([&](git_config** out) { return git_repository_config(out, repo.get()); }), "remote.origin.url");
}

bool uses_lfs(const fs::path& dir) {
    std::ifstream in(dir / ".gitattributes", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    return text.contains("filter=lfs");
}

}  // namespace luban::git
