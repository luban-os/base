// luban.git: a repository read from its remote and put on disk without a git on the machine. The remotes here are
// directories, a server of this program for what a server may answer, and one real one (cap::network).
import std;
import luban.git;
import luban.platform;
import luban.testkit;
import mcpplibs.mwrap.libgit2;
import mcpplibs.os;
import mcpplibs.os.fs;
import mcpplibs.os.net;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace fs = std::filesystem;
namespace git = luban::git;
namespace net = mcpplibs::os::net;

namespace {

struct Scratch {
    fs::path dir = fs::temp_directory_path() / std::format("luban-git-{:x}", std::random_device{}());
    Scratch() { fs::create_directories(dir); }
    ~Scratch() { (void)mcpplibs::os::fs::remove_tree(dir); }
};

std::string text_of(const fs::path& path) { const auto u = path.generic_u8string(); return {u.begin(), u.end()}; }
std::string read(const fs::path& file) { std::ifstream in(file, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
void write(const fs::path& file, std::string_view text) { fs::create_directories(file.parent_path()); std::ofstream(file, std::ios::binary) << text; }

// A repository someone publishes: written with libgit2 itself, on `main`.
class Published {
public:
    explicit Published(fs::path dir) : dir_(std::move(dir)) {
        (void)git::serves("https://example.invalid");
        git_libgit2_init();
        git_repository_init_options init = mcpplibs::mwrap::libgit2::macros::GIT_REPOSITORY_INIT_OPTIONS_INIT;
        init.flags = GIT_REPOSITORY_INIT_MKPATH;
        init.initial_head = "main";
        expect(fatal(eq(git_repository_init_ext(&repo_, text_of(dir_).c_str(), &init), 0))) << git_error_last()->message;
        // What is written here is what is committed: Git for Windows is set to change the ends of lines.
        git_config* config = nullptr;
        git_repository_config(&config, repo_);
        git_config_set_bool(config, "core.autocrlf", 0);
        git_config_free(config);
    }
    ~Published() { git_repository_free(repo_); git_libgit2_shutdown(); }
    Published(const Published&) = delete;
    Published& operator=(const Published&) = delete;

    [[nodiscard]] std::string url() const { return "file://" + std::string(text_of(dir_).starts_with('/') ? "" : "/") + text_of(dir_); }
    [[nodiscard]] git_repository* repo() const { return repo_; }

    // `files` written and committed on `main`; the commit.
    std::string commit(std::initializer_list<std::pair<std::string_view, std::string_view>> files) {
        for (const auto& [name, text] : files) write(dir_ / name, text);
        git_index* index = nullptr;
        git_repository_index(&index, repo_);
        git_index_add_all(index, nullptr, 0, nullptr, nullptr);
        git_oid tree_id{}, parent_id{}, id{};
        git_index_write_tree(&tree_id, index);
        git_index_write(index);
        git_index_free(index);
        git_tree* tree = nullptr;
        git_tree_lookup(&tree, repo_, &tree_id);
        git_signature* who = nullptr;
        git_signature_new(&who, "luban", "luban@example.invalid", 1'700'000'000, 0);
        git_commit* parent = nullptr;
        if (git_reference_name_to_id(&parent_id, repo_, "HEAD") == 0) git_commit_lookup(&parent, repo_, &parent_id);
        const git_commit* parents[] = {parent};
        expect(fatal(eq(git_commit_create(&id, repo_, "HEAD", who, who, nullptr, "a commit", tree, parent != nullptr ? 1 : 0, parents), 0))) << git_error_last()->message;
        git_commit_free(parent);
        git_signature_free(who);
        git_tree_free(tree);
        std::array<char, 41> hex{};
        git_oid_tostr(hex.data(), hex.size(), &id);
        return hex.data();
    }

    // `name` (refs/tags/…, refs/heads/…) at a commit.
    void refer(const char* name, const std::string& commit) {
        git_oid id{};
        git_oid_fromstr(&id, commit.c_str());
        git_reference* made = nullptr;
        expect(fatal(eq(git_reference_create(&made, repo_, name, &id, 1, "test"), 0))) << git_error_last()->message;
        git_reference_free(made);
    }

    // The repository at `url` as the submodule `name`, at the commit its default branch is at.
    void submodule(const std::string& url, const char* name) {
        git_submodule* sm = nullptr;
        expect(fatal(eq(git_submodule_add_setup(&sm, repo_, url.c_str(), name, 1), 0))) << git_error_last()->message;
        git_repository* inner = nullptr;
        expect(fatal(eq(git_submodule_clone(&inner, sm, nullptr), 0))) << git_error_last()->message;
        git_repository_free(inner);
        expect(fatal(eq(git_submodule_add_finalize(sm), 0))) << git_error_last()->message;
        git_submodule_free(sm);
    }

private:
    fs::path dir_;
    git_repository* repo_ { nullptr };
};

// One server for the length of a case: every connection is given to `answer`.
class Server {
public:
    explicit Server(std::function<void(mcpplibs::os::ipc::connection&)> answer) : listener_(std::move(*net::loopback_listener::listen())), answer_(std::move(answer)) {
        serving_ = std::thread([this] {
            while (auto c = listener_.accept()) { if (over_) return; answer_(*c); }
        });
    }
    ~Server() {
        over_ = true;
        (void)net::connect_loopback(listener_.port());
        serving_.join();
    }
    [[nodiscard]] std::string url() const { return std::format("http://127.0.0.1:{}/repo", listener_.port()); }

private:
    net::loopback_listener listener_;
    std::function<void(mcpplibs::os::ipc::connection&)> answer_;
    std::atomic<bool> over_ { false };
    std::thread serving_;
};

std::string why(const auto& result) { return result ? std::string() : std::format("{}: {}", static_cast<int>(result.error().kind), result.error().message); }

}  // namespace

UTest Git__ABranchIsClonedAsOneThatFollowsTheRemote{"Git.ABranchIsClonedAsOneThatFollowsTheRemote", tag{"area:git"}, clause{"GIT-CLONE"}, [] {
    const Scratch at;
    Published remote(at.dir / "remote");
    (void)remote.commit({{"a.txt", "one\n"}});
    const auto tip = remote.commit({{"a.txt", "two\r\n"}, {"dir/b.txt", "b\n"}});
    expect(eq(git::default_branch(remote.url()).value_or(""), std::string("main")));
    expect(eq(git::branch_tip(remote.url(), "main").value_or(""), tip));

    const auto dir = at.dir / "clone";
    const auto done = git::clone({.url = remote.url()}, dir);
    expect(fatal(done.has_value())) << why(done);
    expect(eq(read(dir / "a.txt"), std::string("two\r\n"))) << "the bytes that were committed";
    expect(eq(read(dir / "dir/b.txt"), std::string("b\n")));
    expect(eq(git::head_commit(dir), tip));
    expect(eq(git::origin_url(dir), remote.url()));
    // What the machine's git goes on with: a branch, and what it follows.
    expect(eq(read(dir / ".git/HEAD"), std::string("ref: refs/heads/main\n")));
    const auto config = read(dir / ".git/config");
    expect(config.contains("[branch \"main\"]") && config.contains("merge = refs/heads/main")) << config;
}};

UTest Git__ATagOrACommitIsWhereItWasAskedFor{"Git.ATagOrACommitIsWhereItWasAskedFor", tag{"area:git"}, clause{"GIT-CLONE"}, [] {
    const Scratch at;
    Published remote(at.dir / "remote");
    const auto first = remote.commit({{"a.txt", "one\n"}});
    const auto second = remote.commit({{"a.txt", "two\n"}});
    const auto third = remote.commit({{"a.txt", "three\n"}});
    remote.refer("refs/tags/v2", second);
    remote.refer("refs/heads/next", second);
    struct Case { std::string at, commit; bool whole; };
    int n = 0;
    for (const auto& c : {Case{"v2", second, false}, Case{"v2", second, true}, Case{first, first, false}, Case{first, first, true}, Case{third, third, false},
                          Case{first.substr(0, 10), first, false}, Case{"next", second, false}}) {
        const auto dir = at.dir / std::format("clone-{}", n++);
        const auto done = git::clone({.url = remote.url(), .at = c.at, .whole_history = c.whole}, dir);
        expect(fatal(done.has_value())) << c.at << ": " << why(done);
        expect(eq(git::head_commit(dir), c.commit)) << c.at;
        expect(eq(read(dir / "a.txt"), c.commit == first ? std::string("one\n") : c.commit == second ? "two\n" : "three\n")) << c.at;
    }
}};

// A pull request's branch goes when it is merged; what named its commit is built again.
UTest Git__ACommitNoBranchHoldsAnyMoreIsStillHad{"Git.ACommitNoBranchHoldsAnyMoreIsStillHad", tag{"area:git"}, clause{"GIT-CLONE"}, [] {
    const Scratch at;
    Published remote(at.dir / "remote");
    const auto kept = remote.commit({{"a.txt", "one\n"}});
    const auto left = remote.commit({{"a.txt", "two\n"}});
    remote.refer("refs/pull/1/head", left);
    remote.refer("refs/heads/main", kept);
    for (const bool whole : {true, false}) {
        const auto dir = at.dir / (whole ? "whole" : "alone");
        const auto done = git::clone({.url = remote.url(), .at = left, .whole_history = whole}, dir);
        expect(fatal(done.has_value())) << why(done);
        expect(eq(git::head_commit(dir), left));
        expect(eq(read(dir / "a.txt"), std::string("two\n")));
    }
}};

UTest Git__WhatFailsSaysWhichKindAndLeavesNothing{"Git.WhatFailsSaysWhichKindAndLeavesNothing", tag{"area:git"}, clause{"GIT-FAILURE"}, [] {
    const Scratch at;
    Published remote(at.dir / "remote");
    (void)remote.commit({{"a.txt", "one\n"}});
    const auto dir = at.dir / "clone";
    const auto kind = [&](const git::Wanted& wanted) {
        const auto r = git::clone(wanted, dir);
        expect(!fs::exists(dir)) << wanted.url << ": a failed clone leaves a directory";
        return r ? std::optional<git::Failure>() : std::optional(r.error().kind);
    };
    expect(kind({.url = "git@example.invalid:one/two"}) == git::Failure::Unsupported);
    expect(kind({.url = "ssh://example.invalid/one"}) == git::Failure::Unsupported);
    expect(kind({.url = remote.url(), .at = "no-such-tag"}) == git::Failure::Missing);
    expect(kind({.url = remote.url(), .at = std::string(40, 'a')}) == git::Failure::Missing);
    expect(git::branch_tip(remote.url(), "none").error().kind == git::Failure::Missing);
    // A directory that is there is not written into.
    write(dir / "mine.txt", "mine\n");
    expect(git::clone({.url = remote.url()}, dir).error().kind == git::Failure::Local);
    expect(eq(read(dir / "mine.txt"), std::string("mine\n")));
    expect(git::head_commit(dir).empty() && git::origin_url(dir).empty()) << "a directory that is no clone";
}};

UTest Git__AnUpdateFollowsTheRemoteAndKeepsWhatIsOnlyHere{"Git.AnUpdateFollowsTheRemoteAndKeepsWhatIsOnlyHere", tag{"area:git"}, clause{"GIT-UPDATE"}, [] {
    const Scratch at;
    Published remote(at.dir / "remote");
    (void)remote.commit({{"a.txt", "one\n"}, {"b.txt", "b\n"}});
    const auto dir = at.dir / "clone";
    expect(fatal(git::clone({.url = remote.url()}, dir).has_value()));
    const auto same = git::update(dir, remote.url());
    expect(fatal(same.has_value())) << why(same);

    // A file changed here that the new commit leaves alone stays as it is; the others follow.
    write(dir / "b.txt", "mine\n");
    const auto next = remote.commit({{"a.txt", "two\n"}});
    expect(eq(git::update(dir, remote.url()).value_or("failed"), next));
    expect(eq(read(dir / "a.txt"), std::string("two\n")));
    expect(eq(read(dir / "b.txt"), std::string("mine\n")));
    expect(eq(git::head_commit(dir), next));
    // One that is in its way is replaced, and so is a history that was written anew.
    write(dir / "a.txt", "mine\n");
    const auto over = remote.commit({{"a.txt", "three\n"}});
    expect(eq(git::update(dir, remote.url()).value_or("failed"), over));
    expect(eq(read(dir / "a.txt"), std::string("three\n")));

    // Another address: the clone is of that one from now on.
    Published moved(at.dir / "moved");
    const auto there = moved.commit({{"a.txt", "elsewhere\n"}});
    const auto r = git::update(dir, moved.url());
    expect(eq(r.value_or("failed"), there)) << why(r);
    expect(eq(git::origin_url(dir), moved.url()));
    expect(eq(read(dir / "a.txt"), std::string("elsewhere\n")));
}};

UTest Git__SubmodulesAreAtTheCommitsRecorded{"Git.SubmodulesAreAtTheCommitsRecorded", tag{"area:git"}, clause{"GIT-CLONE"}, [] {
    const Scratch at;
    Published inner(at.dir / "inner"), middle(at.dir / "middle"), outer(at.dir / "outer");
    (void)inner.commit({{"inner.txt", "recorded\n"}});
    middle.submodule(inner.url(), "deep");
    (void)middle.commit({{"middle.txt", "middle\n"}});
    outer.submodule(middle.url(), "third_party/middle");
    (void)outer.commit({{"outer.txt", "outer\n"}});
    (void)inner.commit({{"inner.txt", "later\n"}});

    const auto dir = at.dir / "clone";
    const auto done = git::clone({.url = outer.url(), .submodules = true}, dir);
    expect(fatal(done.has_value())) << why(done);
    expect(eq(read(dir / "third_party/middle/middle.txt"), std::string("middle\n")));
    expect(eq(read(dir / "third_party/middle/deep/inner.txt"), std::string("recorded\n"))) << "at the commit recorded, not at the branch";
    expect(fatal(git::clone({.url = outer.url()}, at.dir / "bare").has_value()));
    expect(!fs::exists(at.dir / "bare/third_party/middle/middle.txt"));
}};

// Git takes each of these for a directory of Windows, and so does a manifest that was written for it.
UTest Git__ADirectoryOfWindowsIsReadHoweverItIsSpelled{"Git.ADirectoryOfWindowsIsReadHoweverItIsSpelled", tag{"area:git"}, clause{"GIT-CLONE"}, only{platform::windows}, [] {
    const Scratch at;
    Published inner(at.dir / "a library");
    (void)inner.commit({{"lib.txt", "lib\n"}});
    Published remote(at.dir / "the remote");
    (void)remote.commit({{"a.txt", "one\n"}});
    remote.submodule(inner.url(), "third_party/lib");
    const auto tip = remote.commit({{"b.txt", "b\n"}});
    const auto slashed = text_of(at.dir / "the remote");
    auto backward = slashed, escaped = slashed;
    std::ranges::replace(backward, '/', '\\');
    for (auto space = escaped.find(' '); space != std::string::npos; space = escaped.find(' ', space)) escaped.replace(space, 1, "%20");
    int n = 0;
    for (const auto& url : {slashed, backward, "file://" + escaped, "file:///" + escaped, "file://localhost/" + escaped}) {
        expect(eq(git::branch_tip(url, "main").value_or("none"), tip)) << url;
        auto into = text_of(at.dir / std::format("clone {}", ++n));
        std::ranges::replace(into, '/', '\\');
        const auto done = git::clone({.url = url, .submodules = true}, fs::path(into));
        expect(fatal(done.has_value())) << url << ": " << why(done);
        expect(eq(git::head_commit(fs::path(into)), tip)) << url;
        expect(eq(read(fs::path(into) / "third_party/lib/lib.txt"), std::string("lib\n"))) << url;
        expect(eq(git::update(fs::path(into), url).value_or("none"), tip)) << url;
    }
}};

// A server may say no, say nothing, or go away: which it was is told, within the bounds the caller gave.
// The variables of git's configuration, as this case states them; what was there comes back.
class Environment {
public:
    Environment() { for (const auto* name : kNames) had_.emplace_back(name, mcpplibs::os::env::get(name)); for (const auto* name : kNames) luban::platform::unset_env_variable(name); }
    ~Environment() { for (const auto& [name, value] : had_) if (value) luban::platform::set_env_variable(name, *value); else luban::platform::unset_env_variable(name); }
    void operator()(const std::string& name, const std::string& value) const { luban::platform::set_env_variable(name, value); }
    void no(const std::string& name) const { luban::platform::unset_env_variable(name); }

private:
    static constexpr std::array kNames{"HOME", "USERPROFILE", "XDG_CONFIG_HOME", "GIT_CONFIG_GLOBAL", "GIT_CONFIG_SYSTEM", "GIT_CONFIG_NOSYSTEM", "GIT_CONFIG_COUNT",
                                       "GIT_CONFIG_KEY_0", "GIT_CONFIG_VALUE_0", "GIT_CONFIG_KEY_1", "GIT_CONFIG_VALUE_1"};
    std::vector<std::pair<std::string, std::optional<std::string>>> had_;
};

UTest Git__TheMachinesConfigurationIsReadWhereGitReadsIt{"Git.TheMachinesConfigurationIsReadWhereGitReadsIt", tag{"area:git"}, clause{"GIT-CONFIG"}, [] {
    const Scratch scratch;
    Published one(scratch.dir / "one"), other(scratch.dir / "other");
    const auto at_one = one.commit({{"a", "1"}}), at_other = other.commit({{"b", "2"}});
    const Environment says;
    says("HOME", text_of(scratch.dir / "home"));
    // An address nobody answers at, which a rule leads to one of the two; one of the net is the machine's git's on Windows.
    const std::string asked = mcpplibs::os::is_windows ? "file:///published.invalid/it" : "https://published.invalid/it";
    const auto rule = [&](const Published& to) { return std::format("[url \"{}\"]\n\tinsteadOf = {}\n", to.url(), asked); };
    const git::Options quick{.connect_timeout_ms = 2000, .idle_timeout_ms = 2000};
    const auto tip = [&] { return git::branch_tip(asked, "main", quick).value_or("none"); };
    expect(eq(tip(), "none"));
    const auto mine = scratch.dir / "home/.gitconfig", named = scratch.dir / "named", system = scratch.dir / "system";
    write(mine, rule(one));
    expect(eq(tip(), at_one)) << "the person's file";
    // A file that is named takes its place, and one that is not there is none.
    write(named, rule(other));
    says("GIT_CONFIG_GLOBAL", text_of(named));
    expect(eq(tip(), at_other)) << "the file that is named";
    says("GIT_CONFIG_GLOBAL", text_of(scratch.dir / "none"));
    expect(eq(tip(), "none")) << "none is asked for, and the person's is not taken in its place";
    write(system, rule(one));
    says("GIT_CONFIG_SYSTEM", text_of(system));
    expect(eq(tip(), at_one)) << "the system's that is named";
    says("GIT_CONFIG_NOSYSTEM", "1");
    expect(eq(tip(), "none")) << "no system's";
    // The environment's own pairs, before every file: a longer match of theirs is the one that is taken, and an unfinished
    // pair is none.
    says("GIT_CONFIG_COUNT", "2");
    says("GIT_CONFIG_KEY_0", std::format("url.{}.insteadOf", other.url()));
    says("GIT_CONFIG_VALUE_0", asked);
    says("GIT_CONFIG_KEY_1", "http.proxy");
    expect(eq(tip(), at_other)) << "a pair of the environment";
    says("GIT_CONFIG_GLOBAL", text_of(named));
    write(named, "[http]\n\tproxy = http://127.0.0.1:1\n" + rule(one));
    // A clone, its submodule and an update go the same way, and keep the address that was asked.
    says.no("GIT_CONFIG_COUNT");
    const auto before = read(named);
    const auto clone = scratch.dir / "clone";
    const auto made = git::clone({.url = asked, .at = "main"}, clone, quick);
    expect(fatal(made.has_value())) << (made ? std::string() : made.error().message);
    expect(eq(read(clone / "a"), "1") && eq(git::origin_url(clone), asked));
    const auto next = one.commit({{"a", "3"}});
    expect(git::update(clone, asked, quick).has_value());
    expect(eq(read(clone / "a"), "3"));
    expect(eq(read(named), before)) << "a person's file is not written";
    // A submodule's address is one of its own, and is reached by the same rule.
    Published outer(scratch.dir / "outer");
    outer.submodule(one.url(), "inner");
    write(scratch.dir / "outer/.gitmodules", std::format("[submodule \"inner\"]\n\tpath = inner\n\turl = {}\n", asked));
    (void)outer.commit({{"o", "o"}});
    const auto with = git::clone({.url = outer.url(), .submodules = true}, scratch.dir / "with", quick);
    expect(fatal(with.has_value())) << (with ? std::string() : with.error().message);
    expect(fs::exists(scratch.dir / "with/inner/a"));
    expect(!read(clone / ".git/config").contains("insteadOf") && !read(clone / ".git/config").contains("127.0.0.1")) << read(clone / ".git/config");
}};

UTest Git__AServerIsWaitedForNoLongerThanAsked{"Git.AServerIsWaitedForNoLongerThanAsked", tag{"area:git"}, clause{"GIT-BOUNDS"}, [] {
    if constexpr (mcpplibs::os::is_windows) {   // an address is the machine's git's there
        expect(git::default_branch("https://example.invalid/one").error().kind == git::Failure::Unsupported);
        return;
    }
    luban::testkit::set_env("NO_PROXY", "127.0.0.1");
    const auto answers = [](std::string status) {
        return [status](mcpplibs::os::ipc::connection& c) {
            (void)c.read();
            (void)c.write("HTTP/1.1 " + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        };
    };
    {
        const Server missing(answers("404 Not Found")), closed(answers("401 Unauthorized")), broken(answers("503 Service Unavailable"));
        expect(git::default_branch(missing.url()).error().kind == git::Failure::Refused);
        expect(git::default_branch(closed.url()).error().kind == git::Failure::Refused);
        expect(git::default_branch(broken.url()).error().kind == git::Failure::Network);
    }
    std::atomic<bool> over { false };
    const Server silent([&](mcpplibs::os::ipc::connection& c) { (void)c.read(); while (!over) std::this_thread::sleep_for(std::chrono::milliseconds(20)); });
    const auto began = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
    const auto r = git::default_branch(silent.url(), {.idle_timeout_ms = 1000});
    expect(fatal(!r.has_value()));
    expect(r.error().kind == git::Failure::Network) << r.error().message;
    expect(lt(spent(), 8.0)) << r.error().message;
    over = true;

    std::atomic<bool> last { false };
    const Server held([&](mcpplibs::os::ipc::connection& c) { (void)c.read(); while (!last) std::this_thread::sleep_for(std::chrono::milliseconds(20)); });
    std::stop_source stop;
    std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); stop.request_stop(); });
    const auto from = spent();
    const auto cancelled = git::default_branch(held.url(), {.stop = stop.get_token()});
    stopper.join();
    last = true;
    expect(fatal(!cancelled.has_value()));
    expect(cancelled.error().kind == git::Failure::Cancelled) << cancelled.error().message;
    expect(lt(spent() - from, 8.0));
}};

UTest Git__ARealRepositoryIsReadOverHttps{"Git.ARealRepositoryIsReadOverHttps", tag{"area:git"}, clause{"GIT-CLONE"}, cap::network, [] {
    if constexpr (mcpplibs::os::is_windows) return;   // an address is the machine's git's there
    const Scratch at;
    const std::string url = "https://github.com/mcpplibs/os";
    const auto branch = git::default_branch(url);
    expect(fatal(branch.has_value())) << why(branch);
    expect(eq(*branch, std::string("main")));
    std::size_t objects = 0;
    const git::Options options{.progress = [&](const git::Progress& p) { objects = p.objects; }};
    const auto done = git::clone({.url = url}, at.dir / "tip", options);
    expect(fatal(done.has_value())) << why(done);
    expect(gt(objects, std::size_t{20}));
    expect(eq(git::head_commit(at.dir / "tip"), git::branch_tip(url, "main").value_or("")));
    expect(fs::exists(at.dir / "tip/mcpp.toml"));
    // A commit no branch is at, by its name alone; and a repository that is not there.
    const std::string old = "8d56444e1bf9d37bac3daa57ccbfcadbd74f30bd";
    const auto by_name = git::clone({.url = url, .at = old}, at.dir / "old");
    expect(fatal(by_name.has_value())) << why(by_name);
    expect(eq(git::head_commit(at.dir / "old"), old));
    const auto none = git::default_branch("https://github.com/mcpplibs/no-such-repository");
    expect(fatal(!none.has_value()));
    expect(none.error().kind == git::Failure::Refused) << none.error().message;
}};
