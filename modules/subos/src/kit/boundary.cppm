export module luban.subos.boundary;

import std;
import nlohmann.json;
import luban.subos.caps;
import luban.subos.spec;

// How a program in an environment is held, in the words of opensubos 16.3 and on every system the
// same: what is said of an environment is the guarantee, never the mechanism that gives it.
export namespace luban::subos::boundary {

enum class Boundary {
    Agreed,      // the program is told what is its own; nothing stops it elsewhere
    Kernel,      // the kernel it shares: it finds no other file, sees and ends no program outside,
                 // and its network is cut as far as was asked
    Separate,    // a kernel of its own
};
std::string_view to_string(Boundary b);

struct Held {
    Boundary boundary{Boundary::Agreed};
    // What the kernel holds, also where it does not hold all that `Kernel` says: `files`, `writes`
    // (reading is free), `programs`, `network`.
    std::vector<std::string> by_kernel;
    // What was asked and is held otherwise (opensubos 16.6): what, why, and how it is had here.
    std::vector<spec::Unmet> otherwise;
};

// A compiled sandbox, a kernel of its own (a machine, another system's), and a program started
// among the host's, `why` nothing holds it.
Held of(const spec::SandboxSpec& spec);
Held separate();
Held agreed(std::string why = {}, std::string fix = {});
// The most this host holds a program with, whatever is asked: for an answer before there is an
// environment (`self doctor --isolation`).
Held best(const caps::Caps& caps);

// One thing in which a running environment is held otherwise than is asked for now.
struct Difference {
    std::string what;       // `boundary`, `network`, `mount`, `unshare`, or the word of the description
    std::string running;    // as it was started; empty: not there
    std::string asked;      // as is asked for now; empty: not there
    bool        weaker { false };    // the running one lets a program do or see more than is asked for
};
// What two descriptions (spec::SandboxSpec::describe) have otherwise, the running one's first. What says nothing of
// isolation is left out: the command, the variables' names, the directory, what was not met. `tools`: directories whose
// files are programs of one version or another, so that a mount of another one, to be read, is no weaker. What is not
// known here counts as weaker, and so does a description that is not there.
std::vector<Difference> differences(const nlohmann::json& running, const nlohmann::json& asked, std::span<const std::filesystem::path> tools = {});

// {"boundary": "kernel", "held": ["files", ...], "otherwise": [{"dimension", "reason", "fix"}]}
nlohmann::json to_json(const Held& held);

}  // namespace luban::subos::boundary
