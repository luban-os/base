// Git repositories, read from where they are published and put on disk, without a git on the machine.
//
// WHAT IS NOT HERE stays the machine's git's, and `Failure` says which of it a call met: an address of ssh
// (`Unsupported`), a repository that asks who is there (`Refused`: git has the credential helpers), a certificate
// that git was told to accept (`Untrusted`), the files of Git LFS (`uses_lfs`).
//
// Every setting is a value the caller states. Of the environment the proxy is read, as luban.http reads it, and what names
// git's configuration, as git reads it: GIT_CONFIG_GLOBAL, GIT_CONFIG_SYSTEM, GIT_CONFIG_NOSYSTEM and the pairs of
// GIT_CONFIG_COUNT. Of that configuration `url.<base>.insteadOf`, `http.proxy` and `http.sslCAInfo` apply.
export module luban.git;

import std;

export namespace luban::git {

enum class Failure {
    Unsupported,    // an address this library does not serve
    Refused,        // the remote answered: there is no such repository, or it asks for a login
    Untrusted,      // the remote's certificate is no trusted one's
    Network,        // no answer, or one that stopped
    Missing,        // the repository has no such branch, tag or commit
    Local,          // the directory could not be read or written
    Cancelled,
};

struct Error {
    Failure kind { Failure::Local };
    std::string message;
};

template<typename T>
using Result = std::expected<T, Error>;

// How far a transfer has come.
struct Progress {
    std::size_t objects { 0 }, total { 0 };
    std::uint64_t bytes { 0 };
};

struct Options {
    int connect_timeout_ms { 30'000 };    // for each address of a host
    int idle_timeout_ms { 60'000 };       // a connection that carries nothing for so long is given up
    std::string extra_ca_file;            // PEM, trusted besides the system's
    std::function<void(const Progress&)> progress;
    std::stop_token stop;
};

// Whether an address is one this library reads: https, http, file, or a directory of this machine. A program built for
// Windows itself reads the last two; an image reads all of them there too.
[[nodiscard]] bool serves(std::string_view url);

// The branch the remote's HEAD names, else `main`, else `master`, whichever it has.
[[nodiscard]] Result<std::string> default_branch(std::string_view url, const Options& options = {});

// The commit `branch` points at now.
[[nodiscard]] Result<std::string> branch_tip(std::string_view url, std::string_view branch, const Options& options = {});

struct Wanted {
    std::string url;
    std::string at;                   // a commit, a tag or a branch; empty: the default branch
    bool whole_history { false };     // else the one commit, as far as the remote gives one alone
    bool submodules { false };        // and theirs, each at the commit the one above records
};

// A clone in `dir`, which does not exist before and, after a failure, does not exist. A branch is checked out as
// one that follows the remote's, a tag or a commit with a detached HEAD; the machine's git goes on with either.
[[nodiscard]] Result<void> clone(const Wanted& wanted, const std::filesystem::path& dir, const Options& options = {});

// The clone in `dir` moved to where the default branch of `url` is now, and the commit it is at. Files changed
// here are kept where the new commit leaves them alone; one that is in its way is replaced.
[[nodiscard]] Result<std::string> update(const std::filesystem::path& dir, std::string_view url, const Options& options = {});

// The commit a clone is at, and the address it was made from; empty where `dir` is no clone.
[[nodiscard]] std::string head_commit(const std::filesystem::path& dir);
[[nodiscard]] std::string origin_url(const std::filesystem::path& dir);

// Whether the commit in `dir` keeps files in Git LFS: what is checked out are the pointers to them.
[[nodiscard]] bool uses_lfs(const std::filesystem::path& dir);

}  // namespace luban::git

// This module's units only.
namespace luban::git {

// One call of the interface: what its connections are given, and why it ended when they or the caller ended it.
struct Operation {
    explicit Operation(const Options& stated);
    ~Operation();
    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;

    const Options& options;
    std::string proxy;                // of `http.proxy`; the environment's comes first
    std::string ca_file;
    std::optional<Error> ended;

    // The call this thread is in: libgit2 makes a connection from the host and the port alone.
    static Operation* current();

private:
    Operation* outer_;
};

// The sockets of this base in the place of libgit2's.
void use_own_sockets();

}  // namespace luban::git
