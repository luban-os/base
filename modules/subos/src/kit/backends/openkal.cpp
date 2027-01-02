module luban.subos.backend.openkal;

import std;
import luban.subos.backend.implementation;
import luban.subos.backend.linux_bwrap;
import luban.subos.caps;
import luban.subos.intent;
import luban.subos.policy;
import luban.subos.spec;

namespace luban::subos::backend::backends {

namespace policy = luban::subos::policy;

namespace {

// How bwrap, which gives the rest, is had: it is not here, or it is and cannot make a sandbox.
std::string by_bwrap(const Caps& caps) {
    return caps.bwrap ? "xlings self doctor --isolation --fix" : "xlings install bwrap";
}

// What a start by openkal gives no way to: each is had with another row, or not at all.
std::vector<sp::Unmet> lacks(const Caps& caps, const in::Intent& i) {
    std::vector<sp::Unmet> out;
    const auto lack = [&](std::string dimension, std::string reason) {
        const auto need = i.need(dimension);
        out.push_back({std::move(dimension), std::move(reason), by_bwrap(caps), need});
    };
    if (!caps.openkal_through.empty() && (i.net.mode == policy::Net::Nat || i.net.mode == policy::Net::Proxy))
        out.push_back({"net", std::format("net={} needs a name space, and this system gives a person's program none", policy::to_string(i.net.mode)),
                       "xlings self doctor --isolation --fix", i.net.mode == policy::Net::Proxy ? policy::Need::Must : i.need("net")});
    if (i.id.neutral) lack("identity", "openkal gives a program no host name of its own");
    // A session's first program forbids it to all that follows; an environment's program is started as it is.
    if (i.disable_userns && i.environment) lack("userns", "openkal does not forbid a name space made inside");
    for (const auto* grant : {"gpu", "camera", "display", "audio", "ssh-agent", "dbus"})
        if (i.grants.contains(grant)) lack(grant, "openkal gives directories, and this is a device or a socket");
    // A file is held to reading by the place it is in: within one that is written it is written. And nothing is put into a
    // directory of this machine's: a file there is the one it has at that name, or bwrap's to show.
    const auto there_already = [](const in::Grant& file, const in::Grant& directory, const fs::path& rest) {
        std::error_code ec;
        return file.writable && fs::equivalent(fs::path(directory.source) / rest, file.source, ec) && !ec;
    };
    const auto misplaced = [&](const in::Grant& file) {
        return std::ranges::any_of(i.mounts, [&](const in::Grant& g) {
            const auto rest = fs::path(file.inside).lexically_relative(g.inside);
            return g.writable && !rest.empty() && rest != "." && *rest.begin() != ".." && !there_already(file, g, rest);
        });
    };
    for (const auto& mount : i.mounts) {
        std::error_code ec;
        if (mount.refused || !fs::is_regular_file(mount.source, ec) || !misplaced(mount)) continue;
        lack("fs", mount.writable ? std::format("openkal gives directories, and {} is a file to be shown in one that is written", mount.source)
                                  : std::format("openkal keeps a directory from being written, and {} is a file in one that is", mount.source));
        break;
    }
    if (std::ranges::any_of(i.mounts, &in::Grant::device)) lack("devices", "openkal gives directories, and no device");
    return out;
}

}  // namespace

Implementation openkal() {
    auto impl = namespaces(sp::Backend::Openkal, "openkal");
    // A system's own root is entered by its owner; here a view of the host is.
    impl.presents_root = false;
    impl.own_namespaces = false;
    impl.available = [](const Caps& caps, const in::Intent& i, fs::path&) -> std::optional<sp::Unmet> {
        if (!caps.openkal) return sp::Unmet{"backend", caps.openkal_missing, caps.openkal_fix, policy::Need::Must};
        if (i.persist != sp::Persist::All)
            return sp::Unmet{"persist", "keeping nothing of a session needs bwrap's memory overlay", by_bwrap(caps), policy::Need::Must};
        // An empty place is a directory on a disk here, not in memory; a volume of its own is bwrap's as it was.
        if (i.storage != sp::Storage::Shared)
            return sp::Unmet{"storage", std::string(sp::to_string(i.storage)) + " storage needs bwrap", by_bwrap(caps), policy::Need::Must};
        return std::nullopt;
    };
    impl.lacks = lacks;
    impl.gates = [](const Caps& c) -> std::vector<GateClaim> {
        if (!c.openkal) return {};
        return {
            {"FsGate", true, Enforced::Kernel, "openkal, the places of a start", ""},
            {"ProcessScope", true, Enforced::Kernel, c.openkal_through.empty() ? "openkal, a process space of the start's own" : "openkal, which lets it reach no other program", ""},
            {"NetGate", true, Enforced::Kernel,
             !c.openkal_through.empty() ? "openkal, the system's network or none"
             : c.pasta ? "openkal, a network of the program's own; nat via pasta, proxy via SOCKS5h relay"
                     : "openkal, a network of the program's own (host, none, SOCKS5h proxy)", ""},
            {"DeviceGate", true, Enforced::Kernel, "openkal, a null device, random numbers and the terminal", ""},
            {"ExecTracer", c.seccomp, Enforced::Kernel, "seccomp user notification (observe=full)", ""},
        };
    };
    return impl;
}

}  // namespace luban::subos::backend::backends
