module luban.subos.boundary;

import std;
import nlohmann.json;
import luban.subos.caps;
import luban.subos.spec;

namespace luban::subos::boundary {

std::string_view to_string(Boundary b) {
    switch (b) {
    case Boundary::Kernel:   return "kernel";
    case Boundary::Separate: return "separate";
    default:                 return "agreed";
    }
}

Held of(const spec::SandboxSpec& s) {
    Held held{.otherwise = s.degraded};
    // A backend with a view of its own shows the program nothing else (its mounts are the kernel's);
    // the write fence leaves reading free; the others are a view the program may leave.
    const bool shows = s.backend == spec::Backend::Bwrap || s.backend == spec::Backend::Openkal;
    if (shows) held.by_kernel.emplace_back("files");
    if (s.backend == spec::Backend::Landlock) held.by_kernel.emplace_back("writes");
    if (s.unshare_pid) held.by_kernel.emplace_back("programs");
    if (s.unshare_net) held.by_kernel.emplace_back("network");
    if (shows && s.unshare_pid) held.boundary = Boundary::Kernel;
    return held;
}

Held separate() { return {.boundary = Boundary::Separate, .by_kernel = {"files", "programs", "network"}}; }

Held agreed(std::string why, std::string fix) {
    Held held;
    if (!why.empty()) held.otherwise.push_back({"boundary", std::move(why), std::move(fix)});
    return held;
}

Held best(const caps::Caps& caps) {
    if (caps.openkal || (caps.bwrap && caps.bwrap->usable)) return {.boundary = Boundary::Kernel, .by_kernel = {"files", "programs", "network"}};
    Held held;
    if (caps.landlock_abi > 0) held.by_kernel.emplace_back("writes");
    return held;
}

nlohmann::json to_json(const Held& held) {
    nlohmann::json out{{"boundary", std::string(to_string(held.boundary))}, {"held", held.by_kernel}, {"otherwise", nlohmann::json::array()}};
    for (const auto& u : held.otherwise)
        out["otherwise"].push_back({{"dimension", u.dimension}, {"reason", u.reason}, {"fix", u.fix}});
    return out;
}

}  // namespace luban::subos::boundary
