module luban.platform.target;

import std;
import mcpplibs.os;

namespace luban::platform {

const Target& build() {
    static const Target value = [] {
        namespace os = mcpplibs::os;
        if constexpr (os::is_image) {
            // An image runs on the system that loaded it, as a program of its own architecture
            // (the runner is the machine's): what it installs is that system's programs of that
            // architecture. The system is known only now; build_os() says "openkal".
            const auto system = os::host() == os::platform::windows ? std::string("windows")
                              : os::host() == os::platform::macos   ? std::string("macosx")
                                                                    : std::string("linux");
            std::string arch(build_arch());
            if (arch == "aarch64" && system == "macosx") arch = "arm64";
            return Target{system, arch};
        } else {
            return Target{std::string(build_os()), std::string(build_arch())};
        }
    }();
    return value;
}

const Target& host() {
    static const Target value = [] {
        Target target = build();
        // The machine's own: a translated program (Rosetta 2, WoW64) is told the machine's.
        const std::string machine = mcpplibs::os::machine::arch();
        if (machine == "aarch64" || machine == "arm64") {
            target.arch = build().os == "macosx" ? "arm64" : "aarch64";
        } else if (machine == "x86_64" || machine == "amd64") {
            target.arch = "x86_64";
        } else if (machine == "riscv64") {
            target.arch = "riscv64";
        } else if (machine == "i386" || machine == "i686" || machine == "x86") {
            target.arch = "x86";
        }
        return target;
    }();
    return value;
}

bool is_emulated() { return build().arch != host().arch; }

}


// ── out-of-line class members ──────────────────────────────────

namespace luban::platform {

std::string Target::str() const { return os + "-" + arch; }

} // namespace luban::platform
