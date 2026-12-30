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

// {"boundary": "kernel", "held": ["files", ...], "otherwise": [{"dimension", "reason", "fix"}]}
nlohmann::json to_json(const Held& held);

}  // namespace luban::subos::boundary
