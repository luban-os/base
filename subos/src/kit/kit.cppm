export module luban.subos.kit;

import std;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.policy;
import luban.subos.spec;

// The light environment's kit (design 2026-12-11 §5.8): a policy, the home, the host's capabilities
// and a call in; the sandbox's specification and the command that starts it out, compiled by the one
// backend table a recipe's hook and a session compile through too. An environment's run makes the policy
// and the call from its declared intent (`[isolation]`: the directories it writes, the directories
// it reads, whether it has the network) and starts the program confined, or says why nothing here
// can; it never starts it unconfined.
export namespace luban::subos::kit {

namespace fs = std::filesystem;

// What starts a confined program: the specification, and the backend's command and environment.
struct Prepared {
    spec::SandboxSpec spec;
    std::vector<std::string> argv;              // the backend's command, the program last
    std::map<std::string, std::string> env;     // the backend's environment, whole
};

// The one entry: the specification the policy and the call compile to on this host, and its start.
// `self` is the program a backend with no view of its own (Landlock, the home redirect) runs as.
std::expected<Prepared, spec::Refusal> prepare(const policy::Policy& policy, const HomeView& home,
                                               const caps::Caps& caps, const spec::Request& request,
                                               const std::string& self = {});

// What an environment declares (`[isolation]`): its paths absolute.
struct Intent {
    bool network { true };
    std::vector<fs::path> write;
    std::vector<fs::path> read;
    // Read-only even beneath a written path: the scope's own state (what its install took), which
    // its programs never change.
    std::vector<fs::path> keep;
};

struct Environment {
    std::string name;      // what its programs see in LUBAN_ENVIRONMENT
    fs::path state;        // its own directory: the program's /home, /tmp and identity files
    Intent intent;
};

// The environment a program runs in, by its variables: none outside one.
std::optional<std::string> inside(const std::map<std::string, std::string>& env);

// An environment's run of `argv` in `cwd` with the caller's variables `env`: the home and the
// system's programs read-only, the intent's paths, the network as declared. A backend that is a
// view and not a boundary (proot, the home redirect) is refused, as is one missing.
std::expected<Prepared, spec::Refusal> prepare(const Environment& environment, const HomeView& home,
                                               const caps::Caps& caps, std::vector<std::string> argv,
                                               std::string cwd, std::map<std::string, std::string> env);

// Starts what was prepared with the caller's streams and waits: the program's exit code (128 and
// the signal when a signal ended it).
std::expected<int, std::string> run(const Prepared& prepared);

}  // namespace luban::subos::kit
