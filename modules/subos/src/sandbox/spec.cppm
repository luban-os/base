export module luban.subos.spec;

import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.policy;

// What a sandbox is, as data (design §16). xlings.confine compiles a policy
// and the host's capabilities into one (part 3 §6.2).
//
// The spec is pure data: every mount in order, every namespace, the whole
// environment, the identity, the command. A provider translates it and
// nothing else (a back end's command, or an environment);
// a provider never decides what a sandbox gets. That is what makes isolation
// testable without a sandbox -- the unit tests compare compiled specs -- and
// it is the only place a security default lives.
export namespace luban::subos::spec {

namespace fs = std::filesystem;

// The variable a light environment's program sees its environment's name in (luban.subos.kit): a
// dispatch inside it starts programs as they are, adding no second layer.
inline constexpr std::string_view kEnvironmentVariable = "LUBAN_ENVIRONMENT";

enum class Backend {
    Openkal,    // held by openkal (luban.subos-core), no program of the system taking part
    Bwrap,      // held by bubblewrap, for what openkal gives no way to
    Agreed,     // held by nothing: the program is told by its environment what is its own
    Fake,
};
enum class Storage { Shared, Image, Tmpfs };

std::string_view to_string(Backend b);
// One a caller may ask for by its name (`--sandbox openkal`); none for another word.
std::optional<Backend> backend_named(std::string_view name);
std::string_view to_string(Storage s);
std::optional<Storage> storage_from_string(std::string_view s);

enum class MountKind {
    RoBind,     // host path, read-only
    Bind,       // host path, read-write
    DevBind,    // device node
    Tmpfs,      // empty, private, gone at exit
    Proc,       // a /proc for the sandbox's pid namespace
    Dev,        // a minimal /dev
    Dir,        // an empty directory
    TmpOverlay, // `src` seen at `dst` with writes kept in memory, gone at exit
};

// What a root's own state keeps after a session (Luban OS architecture §10.1):
// everything (All), its /home only (Home), nothing (None). Home and None put a
// memory overlay over the rest, so every start is the same system.
enum class Persist { All, Home, None };
std::string_view to_string(Persist p);
std::optional<Persist> persist_from_string(std::string_view s);

struct MountOp {
    MountKind kind;
    std::string src;   // host side (binds)
    std::string dst;   // inside
    bool operator==(const MountOp&) const = default;
};

// A requirement the host could not meet.
struct Unmet {
    std::string dimension;   // "fs", "pid", "net", "identity", ...
    std::string reason;
    std::string fix;         // least-privilege remedy, a command when there is one
    luban::subos::policy::Need need { luban::subos::policy::Need::Should };
};

struct Request {
    std::string instance;                     // its name
    fs::path instance_dir;                    // <home>/subos/<name>
    std::string user;                         // login name
    // The instance's persona host name (neutral identity); empty = its name.
    std::string hostname;
    std::vector<std::string> argv;            // empty = the user's shell
    std::string shell { "/bin/sh" };          // $SHELL
    bool interactive { false };               // stdin is a terminal
    Storage storage { Storage::Shared };
    fs::path image_mountpoint;                // Storage::Image
    std::optional<Backend> preferred;         // `--sandbox bwrap|openkal`
    bool kernel_only { false };               // never one that nothing holds
    bool as_it_is { false };                  // with what is here: no package that would hold it is asked for
    std::set<std::string, std::less<>> grants;  // per-call --allow (and legacy --gpu)
    std::map<std::string, std::string> host_env;
    // `--env K=V`: set explicitly by the caller, not inherited. Bounded by
    // the policy (Policy::env_explicit_any).
    std::map<std::string, std::string> explicit_env;
    // What xlings itself sets for a system's session (its prompt's facts:
    // LUBAN_KIND, LUBAN_PERSIST, PS1): nothing of the host, so whatever the
    // policy passes; a caller's own --env of the same name wins where allowed.
    std::map<std::string, std::string> system_env;
    std::string cwd;                          // inside; empty = the user's home
    // A light environment's run (luban.subos.kit, design 2026-12-11 §5.8): the whole home read-only
    // with no instance hidden or bound, the program's own /home and /tmp from instance_dir, and its
    // environment the caller's (the scope's PATH and variables as its dispatch made them).
    bool environment { false };
    std::vector<std::string> publish;         // --publish HOST:SANDBOX (net=nat)
    // A rootfs instance (design part 2 §3.1): the tree that is `/` inside,
    // <subos>/rootfs. Empty for a view of the host.
    fs::path root;
    // Host facts the compiler must not read itself, so a test can pin them.
    std::function<bool(std::string_view)> host_exists;
    // Where a host path resolves (its symlinks followed), likewise.
    std::function<std::string(std::string_view)> host_resolve;
    // Whether a host path is a device node, likewise.
    std::function<bool(std::string_view)> host_device;
    // The host's GPU as the host door gives it (`devices gpu`, H2): its nodes and the views beside
    // them, or why none is given; asked only when the GPU is granted.
    std::vector<std::string> gpu_nodes;
    std::vector<std::string> gpu_views;
    std::string gpu_absent;
    std::vector<MountOp> root_mounts; // Owner-checked, private skeleton and exact RO leaves.
    Persist persist { Persist::All };     // a root's state after the session
    // Who logs in to a root (part 3 §6.1): its passwd's answer. root unless
    // the root names another (etc/luban/login) or the call does (--user).
    struct RootLogin {
        std::string name { "root" };
        unsigned uid { 0 };
        unsigned gid { 0 };
        std::string home { "/root" };
    } root_login;
};

struct SandboxSpec {
    Backend backend { Backend::Fake };
    fs::path backend_bin;
    std::vector<std::string> through;         // held by openkal, by another program (luban.subos.held); empty: by this one
    std::vector<MountOp> mounts;              // in application order
    bool unshare_user { false };
    bool unshare_pid { false };
    bool unshare_ipc { false };
    bool unshare_uts { false };
    bool unshare_net { false };
    bool net_nat { false };                   // a private network, egress through pasta
    bool net_proxy { false };                 // loopback-only netns, declared SOCKS5h exit
    std::string proxy_url;
    fs::path pasta_bin;
    bool host_loopback { false };             // grant: reach the host's own services
    std::vector<std::string> publish;         // "8080:80" host:sandbox TCP ports
    bool disable_userns { false };
    bool die_with_parent { false };
    bool new_session { false };
    bool block_tiocsti { false };
    std::string hostname;
    // The ids inside the user namespace (bwrap --uid/--gid): a rootfs
    // instance runs as its own root, as a container does.
    std::optional<unsigned> uid;
    std::optional<unsigned> gid;
    // clear_env: the sandbox sees exactly `env`. Otherwise the caller's
    // environment is inherited and `env` is applied on top (Legacy).
    bool clear_env { false };
    std::map<std::string, std::string> env;
    fs::path cwd;                             // inside
    std::vector<std::string> argv;            // the command inside
    std::vector<Unmet> degraded;              // Should-items not met

    nlohmann::json describe() const;          // for status, audit, golden tests
};

struct Refusal {
    std::vector<Unmet> missing;               // Must-items not met
};

}  // namespace luban::subos::spec
