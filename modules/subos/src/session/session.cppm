export module luban.subos.session;

import std;
import nlohmann.json;
import luban.subos.home_view;
import luban.subos.policy;
import luban.subos.confine;

// Sessions (design §12, §16): one running sandbox per instance, hosted by a
// supervisor outside it.
//
//   host:     supervisor (an xlings process) -- the session's name, audit
//                 |  started through luban.subos.confine: a channel at its input,
//                 |  the backend and all it starts one unit (session family
//                 |  design §2a, S3b)
//   sandbox:  session-init (xlings in an internal mode, the first process)
//                 |-- the main command (the shell of `use`, or `--cmd`)
//                 `-- commands that joined (`exec`, a second `use`)
//
// A client joins by connecting to the name "session" in <home>/run/subos/<n>/
// (a mcpplibs.os channel) and handing over its standard input, output and
// error as streams. The supervisor records the request and hands request and
// streams to session-init on its channel; the command inside reads and writes
// the client's terminal or pipes directly -- nothing relays the bytes. The
// exit status comes back the same way. Clients never talk to the sandbox:
// only the supervisor does, so the sandbox cannot answer for it.
//
// Messages are one JSON object each, the streams handed over with the message
// they belong to (luban.subos.session.wire). No program is given a
// descriptor by its number.
export namespace luban::subos::session {

namespace fs = std::filesystem;

// Exit codes (design §12.2), shared by every surface that runs a command.
inline constexpr int kExitSetup = 125;      // failed before the command started
inline constexpr int kExitCannotRun = 126;  // found, could not be executed
inline constexpr int kExitNotFound = 127;   // not found
inline constexpr int kExitTimeout = 124;    // --timeout
// signal n -> 128 + n

// What a live session publishes in run/subos/<n>/session.json.
struct Info {
    std::string instance;
    std::string id;
    int supervisor_pid { 0 };
    int sandbox_pid { 0 };
    std::string started;            // UTC
    std::string backend;
    std::string digest;             // of `isolation`: a join that asks for another is the caller's to judge
    nlohmann::json isolation;       // how it is held, as it was started (Launch::isolation); none: not known
    int ttl { 0 };                  // idle seconds after the last command; 0 = until stop
    bool detached { false };        // started by `subos start`
    // What a root keeps of it (all | home | none): a join that asks for the same joins.
    std::string persist { "all" };
};

// Idle seconds a session started for terminals (`subos use`, interactive)
// lives after its last one leaves: every terminal joins it as a peer, any of
// them leaves at once (Luban 2026-10-18 design §12).
inline constexpr int kPeerIdleSeconds = 3;

nlohmann::json to_json(const Info& i);
Info info_from_json(const nlohmann::json& j);

// The live session of an instance. A session.json whose supervisor is gone
// is stale: it is removed, and the instance has no session.
std::optional<Info> find(const luban::subos::HomeView& home, std::string_view instance);
std::vector<Info> list(const luban::subos::HomeView& home);

// ── Hosting ──────────────────────────────────────────────────────────

struct Launch {
    std::string instance;
    std::vector<std::string> argv;               // the backend's argv, session-init inside
    std::map<std::string, std::string> env;      // the backend's environment
    // Held by openkal and no backend's program (`argv` is session-init itself): what it finds, and the
    // directory of what was made for this session alone, which goes with it.
    std::optional<luban::subos::confine::Within> within;
    fs::path view;
    std::string backend;
    std::string digest;
    // What `digest` is of: the sandbox's description (SandboxSpec::describe()) without what every call has its own of,
    // its command, variables and directory. The session's record keeps it, to be held against what a later call asks for
    // (boundary::differences). No password is in it.
    nlohmann::json isolation;
    nlohmann::json spec;                         // SandboxSpec::describe(), for the audit
    bool audit_required { false };              // locked: refuse/terminate on a lost record
    std::map<std::string, std::string> exec_env; // base environment of joined commands
    std::vector<std::string> env_pass;           // what a joined command may add
    std::string default_cwd;                     // inside
    int ttl { 0 };
    bool detached { false };
    // Detached: `argv` ends with a command of its own, which the session is started for: it ends with it, and its output
    // is the session's log.
    bool command { false };
    std::string persist { "all" };
    // Attached only: end the session after this long and return 124.
    std::optional<std::chrono::milliseconds> timeout;
    // net=nat: pasta's argv without its target. The sandbox then has a network
    // namespace of its own (in_private_network), which pasta joins.
    std::vector<std::string> pasta;
    std::string proxy_url;                     // Linux, no-route netns and private relay
    bool trace_net { false };                  // nat connect/sendto attempts
    // The broker (luban.subos.broker): set, the supervisor listens on
    // HomeView::broker_socket and runs what the policy allows with `exe`
    // (this client, on the host) in `broker_env`.
    std::optional<luban::subos::policy::Policy> broker_policy;
    std::vector<std::string> broker_exe;
    std::map<std::string, std::string> broker_env;
    // observe=full (design §22): every program executed in the sandbox is
    // recorded, through a seccomp user-notification filter on execve.
    bool trace_exec { false };
    // observe>=standard: host paths mapped read-write; what changed in them
    // during the session is listed when it ends.
    std::vector<std::string> rw_paths;
    // Trusted owner code refreshes a root's checked mount view before a
    // successful broker result becomes visible inside the sandbox.
    std::function<std::expected<void, std::string>(std::span<const int, 3>)> refresh_root;
    std::function<void()> finalize_root;
    // The root view as data (`root_view::View::state()`): a detached session's
    // supervisor, a program of its own, takes it over and makes the two
    // functions above of it (S3c).
    nlohmann::json root_view;
};

// A Launch as data, for the supervisor a detached session starts (S3c): all
// of it but the two functions, which the supervisor makes of `root_view`.
nlohmann::json to_json(const Launch& l);
std::expected<Launch, std::string> launch_from_json(const nlohmann::json& j);

// What session-init reads from its environment (`host` sets them; none is a
// descriptor's number): its idle TTL, whether it captures the root's mount
// view for the owner.
inline constexpr std::string_view kTtlEnv = "XLINGS_SESSION_TTL";
inline constexpr std::string_view kRootViewEnv = "XLINGS_SESSION_ROOT_VIEW";
// The terminal-injection filter (TIOCSTI, TIOCLINUX): session-init puts it up
// itself for everything it starts (SF7), where bwrap was handed it before.
inline constexpr std::string_view kBlockInjectionEnv = "XLINGS_SESSION_BLOCK_TIOCSTI";
// The same way, for a policy that lets no program inside make a user namespace.
inline constexpr std::string_view kForbidUsersEnv = "XLINGS_SESSION_FORBID_USERNS";
// What a command of a session has in its own environment: `<the session's id>/<its number>`.
inline constexpr std::string_view kCommandEnv = "XLINGS_SESSION_COMMAND";

// Run the session to its end. Attached: returns the main command's exit code
// (128+n for a signal). Detached: starts a supervisor that outlives this
// process -- `xlings __session-supervise`, no terminal, its output the
// instance's session.log, the Launch handed over on the channel at its input
// -- and returns 0 once the session is ready, or kExitSetup. One with a command
// is ready when that has started.
int host(const luban::subos::HomeView& home, Launch launch);

// The session in this process, to its end, `ready` told once whether it started: what a program
// holding the Launch's functions itself runs on a thread of its own (a test's fixture with a root
// view of its own making). `host` is the product's way in.
int supervise_here(const luban::subos::HomeView& home, Launch launch, std::function<void(bool)> ready);

// `xlings __session-supervise`: the Launch and the session's Info from the
// channel at its input, `take_over` making the Launch's functions of its
// `root_view`, then the session to its end; the caller is told once whether
// it started.
int supervise_started(const luban::subos::HomeView& home,
                      const std::function<std::expected<void, std::string>(Launch&)>& take_over);

// ── Joining ──────────────────────────────────────────────────────────

struct ExecRequest {
    std::vector<std::string> argv;
    std::map<std::string, std::string> env;      // candidates; filtered by the session
    std::string cwd;                             // empty = the session's default
    std::optional<std::chrono::milliseconds> timeout;
    bool tty { false };
    // The login shell as the root's passwd says now, the joined command's
    // SHELL: the session's own is the one it started with.
    std::string shell;
};

struct ExecResult {
    int exit_code { kExitSetup };
    std::string phase;          // "setup" when it never started
    std::string error;
};

// Run a command in the live session of `instance`, with this process's
// stdin/stdout/stderr.
ExecResult join(const luban::subos::HomeView& home, std::string_view instance, const ExecRequest& request);

// A joined command's environment: the session's own, what the request
// passed that the policy lets in (`pass`: names, `PREFIX*`), and SHELL as
// the request names it now -- a login shell changed while the session ran.
std::map<std::string, std::string> joined_env(const std::map<std::string, std::string>& session_env,
                                              const nlohmann::json& request, const std::vector<std::string>& pass);

// What runs in a live session.
struct Command {
    std::int64_t number { 0 };                     // 0: the command the session was started for
    std::vector<std::string> argv;                 // as it was asked for; it may hold a secret
    bool tty { false };                            // on a terminal: most likely somebody is at it
    std::chrono::system_clock::time_point since;
    bool here { false };                           // the one this process runs in
};

// The commands that run in the live session of `instance`, by their number: what its end would end. Nothing where
// no session runs, and where it was started by a release that does not tell.
std::optional<std::vector<Command>> who(const luban::subos::HomeView& home, std::string_view instance);

// How long what runs in a session has to end by itself.
inline constexpr std::chrono::milliseconds kGrace { 5000 };
inline constexpr std::chrono::milliseconds kMostGrace { 3'600'000 };

// Ask a live session to end, and wait for it. Each command is asked to end, and one on a terminal is told that the
// terminal goes; the sandbox ends with the last of them, and outright after `grace`. No other command joins
// meanwhile. A session of an older release ends at once. The host door ends the sandbox when the supervisor does not.
bool stop(const luban::subos::HomeView& home, std::string_view instance, std::chrono::milliseconds grace = kGrace);

// ── net=nat ──────────────────────────────────────────────────────────

// A bwrap command whose sandbox has a network namespace of its own, which pasta joins before the
// confined program goes on (luban.subos.confine). bwrap is the program a system lets make namespaces
// where it restricts who may (Ubuntu's AppArmor), so nothing else here makes one. The starter asks for
// it and the command it was handed does not (`provider::bwrap_argv`): an image and the native entry it
// starts a session through can be of two releases.
std::vector<std::string> in_private_network(std::vector<std::string> argv);

// ── Inside ───────────────────────────────────────────────────────────

// `xlings __session-init [-- <argv...>]`: the sandbox's first process.
int session_init(std::span<const std::string> argv);

}  // namespace luban::subos::session
