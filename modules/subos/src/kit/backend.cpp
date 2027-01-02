module luban.subos.backend;

import std;
import luban.subos.backend.implementation;
import luban.subos.backend.openkal;
import luban.subos.backend.linux_bwrap;
import luban.subos.backend.agreed;
import luban.subos.backend.provider;
import luban.subos.backend.common;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.intent;
import luban.subos.network;
import luban.subos.policy;
import luban.subos.spec;

namespace luban::subos::backend {

namespace policy = luban::subos::policy;
namespace network = luban::subos::network;
using sp::MountKind;
using common::posix;

std::span<const Implementation> implementations() {
    static const std::vector<Implementation> all{
        backends::openkal(), backends::linux_bwrap(), backends::agreed(), backends::fake()};
    return all;
}

const Implementation* find(sp::Backend backend) {
    for (const auto& impl : implementations())
        if (impl.backend == backend) return &impl;
    return nullptr;
}

namespace {

std::unexpected<sp::Refusal> refuse(sp::Unmet u) {
    u.need = luban::subos::policy::Need::Must;
    return std::unexpected(sp::Refusal{.missing = {std::move(u)}});
}

// Which implementation runs it here: the first that holds all that is asked, in the order of the table
// -- openkal, then bwrap -- else the first of them that runs, whose lack is then a requirement not met.
// A named backend is honoured or refused. Where nothing holds a program and a package of the index would,
// that package is asked for; where none would, the program is started all the same, told what is its own --
// unless it has to be held (`kernel_only`). That a system's own root has to be is said where it is looked at.
std::expected<std::pair<const Implementation*, fs::path>, sp::Refusal>
select(const in::Intent& intent, const Caps& caps, std::optional<sp::Backend> preferred, bool kernel_only, bool as_it_is) {
    fs::path chosen;
    auto take = [&](sp::Backend b) -> std::expected<std::pair<const Implementation*, fs::path>, sp::Refusal> {
        const auto* impl = find(b);
        if (auto why = impl->available(caps, intent, chosen)) return refuse(*why);
        return std::pair{impl, chosen};
    };
    if (preferred) return take(*preferred);
    const auto holds_all = [&](sp::Backend b) {
        const auto* impl = find(b);
        return !impl->available(caps, intent, chosen) && (intent.root.empty() || impl->presents_root) &&
               (!impl->lacks || impl->lacks(caps, intent).empty());
    };
    if (holds_all(sp::Backend::Openkal)) return take(sp::Backend::Openkal);
    if (caps.bwrap && caps.bwrap->usable) return take(sp::Backend::Bwrap);
    // Of a system's own root it says what that needs.
    if (caps.openkal) return take(sp::Backend::Openkal);
    // bwrap holds one on a Linux that is too old for openkal.
    const auto package = !caps.openkal_fix.empty() ? caps.openkal_fix : caps.platform == "linux" && !caps.bwrap ? std::string("xlings install bwrap") : std::string{};
    if ((package.empty() || as_it_is) && !kernel_only) return take(sp::Backend::Agreed);
    return refuse({"backend", "nothing here holds a program" + (caps.openkal_missing.empty() ? std::string{} : ": " + caps.openkal_missing),
                   package.empty() ? "xlings self doctor --isolation --fix" : package, luban::subos::policy::Need::Must});
}

}  // namespace

std::optional<std::string> package_that_gives(std::span<const sp::Unmet> lacking) {
    for (const auto& unmet : lacking)
        for (const std::string_view brings : {"xlings install ", "xlings update "}) {
            if (!unmet.fix.starts_with(brings)) continue;
            // A fix that offers a choice names no one package.
            if (auto package = unmet.fix.substr(brings.size()); !package.contains(' ')) return package;
        }
    return std::nullopt;
}

std::expected<sp::SandboxSpec, sp::Refusal> compile(const luban::subos::policy::Policy& pol, const HomeView& home,
                                                    const Caps& caps, const sp::Request& r) {
    const auto i = subos::intent::lower(pol, home, r);
    auto selected = select(i, caps, r.preferred, r.kernel_only, r.as_it_is);
    if (!selected) return std::unexpected(selected.error());
    const auto& impl = *selected->first;
    sp::SandboxSpec s;
    s.backend = impl.backend;
    s.backend_bin = selected->second;
    if (s.backend == sp::Backend::Openkal) s.through = caps.openkal_through;

    // ── filesystem ───────────────────────────────────────────────────
    const bool rootfs = !i.root.empty();
    if (rootfs && !impl.presents_root) {
        // The cause first: a root needs bwrap, and what stands between this
        // host and one. Naming another back end instead sent the user to a
        // second command to learn that AppArmor was the reason.
        if (caps.platform == "linux" && !r.preferred && caps.bwrap && !caps.bwrap->usable) {
            auto why = caps.bwrap->probe_output.substr(0, caps.bwrap->probe_output.find('\n'));
            return refuse({"root", "a rootfs SubOS needs bwrap, and bwrap cannot make a sandbox here"
                                       + (why.empty() ? std::string{} : ": " + why),
                           "xlings self doctor --isolation --fix  (one sudo: a root-owned bwrap with a narrow "
                           "AppArmor profile)", luban::subos::policy::Need::Must});
        }
        if (caps.platform == "linux" && !r.preferred && !caps.bwrap)
            return refuse({"root", "a rootfs SubOS needs bwrap, and this host has none",
                           "xlings install bwrap", luban::subos::policy::Need::Must});
        return refuse({"root", std::string(sp::to_string(s.backend)) + " cannot present a root: a rootfs SubOS needs bwrap",
                       "xlings self doctor --isolation", luban::subos::policy::Need::Must});
    }
    if (auto refused = impl.view(i, home, s)) return refuse(*refused);

    // ── processes and terminal (S0, design §16) ──────────────────────
    impl.processes(i, s);

    // ── network, identity, nested namespaces (design §19) ────────────
    // What the policy asks for and this backend cannot give is collected;
    // Must-items refuse below, Should-items degrade with a reason.
    std::vector<sp::Unmet> unmet;
    if (impl.lacks) unmet = impl.lacks(caps, i);
    const bool kernel = impl.kernel;
    // Held by another program where the system gives no name space: a network is then used or not, and never one of its own
    // (what it lacks says so).
    const bool own_network = kernel && s.through.empty();
    const auto backend_name = std::string(sp::to_string(s.backend));
    if (i.net.mode == luban::subos::policy::Net::None) {
        if (kernel) s.unshare_net = true;
        else unmet.push_back({"net", backend_name + " cannot isolate the network",
                              "xlings self doctor --isolation", i.need("net")});
    } else if (i.net.mode == luban::subos::policy::Net::Nat || i.net.mode == luban::subos::policy::Net::Proxy) {
        if (i.environment) {
            // Neither is set up before the program runs: it would have the system's network, or none that works.
            unmet.push_back({"net", std::format("a declared environment's program is started as it is, and {} is set up before a program runs",
                                                luban::subos::policy::to_string(i.net.mode)),
                             "net = \"none\" or \"host\", or a SubOS entered by `xlings subos use`", luban::subos::policy::Need::Must});
        } else if (kernel && !own_network) {
            // Said by what it lacks.
        } else if (kernel && i.net.mode == luban::subos::policy::Net::Nat && caps.pasta) {
            s.unshare_net = true;
            s.net_nat = true;
            s.pasta_bin = *caps.pasta;
            s.host_loopback = i.net.host_loopback;
            s.publish = i.net.publish;
        } else if (!kernel) {
            unmet.push_back({"net", backend_name + " cannot isolate the network",
                             "xlings self doctor --isolation",
                             i.net.mode == luban::subos::policy::Net::Proxy ? luban::subos::policy::Need::Must : i.need("net")});
        } else if (i.net.mode == luban::subos::policy::Net::Nat) {
            unmet.push_back({"net", "net=nat needs pasta: " + (caps.pasta_missing.empty()
                                 ? std::string("pasta (passt) is not installed") : caps.pasta_missing),
                             caps.pasta_missing.empty() || caps.pasta_missing.contains("not installed") ? "xlings install passt" : "--net none for no network",
                             i.need("net")});
        } else if (caps.platform != "linux") {
            unmet.push_back({"net", "net=proxy requires a Linux network namespace", "--net none",
                             luban::subos::policy::Need::Must});
        } else if (const auto proxy = luban::subos::network::parse_proxy(i.net.proxy); !proxy) {
            unmet.push_back({"net", proxy.error(),
                             std::format("xlings subos config {} --proxy socks5h://HOST:PORT", i.instance),
                             luban::subos::policy::Need::Must});
        } else {
            s.unshare_net = true;
            s.net_proxy = true;
            s.proxy_url = i.net.proxy;
        }
    }
    if (!i.net.publish.empty() && !s.net_nat)
        unmet.push_back({"publish", "--publish needs net=nat (a private network to publish from)",
                         "--net nat", i.need("publish")});
    // A Luban system is its own machine to its processes (part 3 §6.2): it
    // has its own host name, as a neutral identity does.
    if (!i.root.empty() && kernel && !i.id.neutral)
        s.hostname = i.id.hostname.empty() ? i.instance : i.id.hostname;
    if (i.id.neutral) {
        if (kernel && !impl.own_namespaces) {
            // Said by what it lacks.
        } else if (kernel) s.hostname = i.id.hostname.empty() ? i.instance : i.id.hostname;
        else unmet.push_back({"identity", "the host name cannot be changed without namespaces", "",
                              i.need("identity")});
    }
    if (i.disable_userns && kernel && !impl.own_namespaces) {
        s.disable_userns = !i.environment;    // else said by what it lacks
    } else if (i.disable_userns) {
        // A setuid bwrap does not support --disable-userns: the probe says
        // so before the entry, never bwrap after it.
        const auto cannot = s.backend == sp::Backend::Bwrap && caps.bwrap ? caps.bwrap->disable_userns_fails
                                                                           : std::string{};
        if (kernel && cannot.empty()) {
            s.unshare_user = true;
            s.disable_userns = true;
        } else if (kernel) {
            unmet.push_back({"userns", "this bwrap cannot forbid nested user namespaces (" + cannot + ")",
                             "xlings self doctor --isolation --fix  (one sudo: a root-owned bwrap with a "
                             "narrow AppArmor profile)", i.need("userns")});
        } else {
            unmet.push_back({"userns", "nested user namespaces cannot be forbidden here", "", i.need("userns")});
        }
    }
    if (!kernel) {
        for (auto& d : s.degraded) d.need = i.need(d.dimension);
        for (auto& d : s.degraded) unmet.push_back(d);
        s.degraded.clear();
        const auto why = caps.openkal_missing.empty() ? std::string("nothing here holds a program") : caps.openkal_missing;
        for (const auto* dimension : {"fs", "pid"}) unmet.push_back({dimension, why, caps.openkal_fix, i.need(dimension)});
    }

    // ── mounts (design §11) and named grants (§21.2) ─────────────────
    for (const auto& m : i.mounts) {
        if (m.refused) {
            unmet.push_back({"mount", *m.refused, "", luban::subos::policy::Need::Must});
            continue;
        }
        if (!kernel) {
            // No view to map into: a path is reached where it is.
            if (posix(m.inside) != posix(m.source))
                unmet.push_back({"mount", m.source + ": a start that nothing holds finds no path elsewhere (" + m.inside + ")",
                                 "--mount " + m.source + " (the same path inside)", luban::subos::policy::Need::Must});
            else if (!m.writable)
                unmet.push_back({"mount", m.source + ": nothing here keeps it from being written",
                                 "xlings self doctor --isolation", i.need("fs")});
            continue;
        }
        s.mounts.push_back({m.device ? MountKind::DevBind : m.writable ? MountKind::Bind : MountKind::RoBind,
                            posix(m.source), posix(m.inside)});
    }
    // Each grant opens exactly one thing: a socket file bound in, its
    // variable pointed at it -- never the host's whole runtime directory.
    std::map<std::string, std::string> grant_env;
    {
        const auto& grants = i.grants;
        auto host_env = [&](std::string_view k) -> std::string {
            auto it = i.host_env.find(std::string(k));
            return it == i.host_env.end() ? std::string{} : it->second;
        };
        const std::string runtime = "/tmp/.xlings-runtime";
        bool used_runtime = false;
        auto bind_socket = [&](const std::string& src, const std::string& dst) {
            s.mounts.push_back({MountKind::Bind, src, dst});
        };
        if (grants.contains("display")) {
            bool any = false;
            if (auto d = host_env("DISPLAY"); !d.empty() && i.exists("/tmp/.X11-unix")) {
                bind_socket("/tmp/.X11-unix", "/tmp/.X11-unix");
                grant_env["DISPLAY"] = d;
                if (auto xa = host_env("XAUTHORITY"); !xa.empty() && i.exists(xa)) {
                    s.mounts.push_back({MountKind::RoBind, xa, "/tmp/.xlings-xauthority"});
                    grant_env["XAUTHORITY"] = "/tmp/.xlings-xauthority";
                }
                any = true;
            }
            if (auto w = host_env("WAYLAND_DISPLAY"), xdg = host_env("XDG_RUNTIME_DIR");
                !w.empty() && !xdg.empty() && i.exists(xdg + "/" + w)) {
                bind_socket(xdg + "/" + w, runtime + "/" + w);
                grant_env["WAYLAND_DISPLAY"] = w;
                used_runtime = true;
                any = true;
            }
            if (!any) unmet.push_back({"display", "no X11 or Wayland display on this host", "", luban::subos::policy::Need::Should});
        }
        if (grants.contains("audio")) {
            bool any = false;
            const auto xdg = host_env("XDG_RUNTIME_DIR");
            if (!xdg.empty() && i.exists(xdg + "/pulse/native")) {
                bind_socket(xdg + "/pulse/native", runtime + "/pulse/native");
                grant_env["PULSE_SERVER"] = "unix:" + runtime + "/pulse/native";
                used_runtime = any = true;
            }
            if (!xdg.empty() && i.exists(xdg + "/pipewire-0")) {
                bind_socket(xdg + "/pipewire-0", runtime + "/pipewire-0");
                used_runtime = any = true;
            }
            if (!any) unmet.push_back({"audio", "no PulseAudio or PipeWire socket on this host", "", luban::subos::policy::Need::Should});
        }
        if (grants.contains("camera")) {
            bool any = false;
            for (int k = 0; k < 10; ++k) {
                auto dev = std::format("/dev/video{}", k);
                if (i.exists(dev)) { s.mounts.push_back({MountKind::DevBind, dev, dev}); any = true; }
            }
            if (!any) unmet.push_back({"camera", "no /dev/video* on this host", "", luban::subos::policy::Need::Should});
        }
        if (grants.contains("ssh-agent")) {
            if (auto sock = host_env("SSH_AUTH_SOCK"); !sock.empty() && i.exists(sock)) {
                bind_socket(sock, "/tmp/.xlings-ssh-agent");
                grant_env["SSH_AUTH_SOCK"] = "/tmp/.xlings-ssh-agent";
            } else {
                unmet.push_back({"ssh-agent", "SSH_AUTH_SOCK is not set to a socket on this host", "",
                                 luban::subos::policy::Need::Should});
            }
        }
        if (grants.contains("dbus")) {
            auto addr = host_env("DBUS_SESSION_BUS_ADDRESS");
            auto path = addr.starts_with("unix:path=") ? addr.substr(10, addr.find(',') - 10) : std::string{};
            if (!path.empty() && i.exists(path)) {
                bind_socket(path, "/tmp/.xlings-dbus");
                grant_env["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=/tmp/.xlings-dbus";
            } else {
                unmet.push_back({"dbus", addr.empty() ? "no session bus on this host"
                                                      : "the session bus is not a socket file (abstract address)",
                                 "", luban::subos::policy::Need::Should});
            }
        }
        if (used_runtime) grant_env["XDG_RUNTIME_DIR"] = runtime;
        if (!kernel) {
            // Nothing to bind: the host's sockets are where they are. A grant
            // passes the variables that name them, and only those.
            s.mounts.clear();
            grant_env.clear();
            auto pass = [&](std::initializer_list<const char*> names) {
                for (auto n : names) if (auto v = host_env(n); !v.empty()) grant_env[n] = v;
            };
            if (grants.contains("display")) pass({"DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR"});
            if (grants.contains("audio")) pass({"PULSE_SERVER", "XDG_RUNTIME_DIR"});
            if (grants.contains("ssh-agent")) pass({"SSH_AUTH_SOCK"});
            if (grants.contains("dbus")) pass({"DBUS_SESSION_BUS_ADDRESS"});
        }
    }

    // The GPU a grant asked for and the host door did not give (H2): judged with the rest, so
    // --no-degrade (or a policy's `needs`) refuses where it would otherwise enter without it.
    for (auto it = s.degraded.begin(); it != s.degraded.end();) {
        if (it->dimension != "gpu") { ++it; continue; }
        unmet.push_back(*it);
        it = s.degraded.erase(it);
    }
    sp::Refusal refusal;
    for (auto& u : unmet) {
        if (u.need == luban::subos::policy::Need::Must) refusal.missing.push_back(u);
        else s.degraded.push_back(u);
    }
    if (!refusal.missing.empty()) return std::unexpected(std::move(refusal));

    // ── environment and command ──────────────────────────────────────
    s.clear_env = i.env.clear;
    if (s.clear_env) {
        for (auto& [k, v] : i.host_env)
            if (luban::subos::policy::env_name_matches(k, i.env.pass)) s.env[k] = v;
    }
    if (i.environment) {
        s.env[std::string(sp::kEnvironmentVariable)] = i.instance;
    } else {
        s.env["XLINGS_ACTIVE_SUBOS"] = i.instance;
        s.env["XLINGS_SUBOS_MODE"] = "sandbox";
        const bool windows = caps.platform == "windows";
        s.env["XLINGS_SUBOS_LIB"] = windows ? (i.instance_dir / "lib").string() : posix(i.instance_dir / "lib");
    }
    impl.finish(i, home, caps, grant_env, s);
    if (const auto names = home.nat_resolver(); s.net_nat && i.exists(posix(names))) {
        std::erase_if(s.mounts, [](const sp::MountOp& m) { return m.dst == "/etc/resolv.conf"; });
        s.mounts.push_back({sp::MountKind::RoBind, posix(names), "/etc/resolv.conf"});
    }
    // The clipboard grants (Luban OS design part 2 §9.2b): the names programs
    // already call for a clipboard -- wl-copy, wl-paste, xclip, xsel -- first
    // on PATH, linked by session-init to the session's xlings, which reaches
    // the host's clipboard through the broker. Not the display.
    const bool shows = s.backend == sp::Backend::Bwrap || s.backend == sp::Backend::Openkal;
    if (shows && (i.grants.contains("clipboard") || i.grants.contains("clipboard-paste"))) {
        // The links are made inside; the root openkal gives is only read.
        if (s.backend == sp::Backend::Openkal)
            s.mounts.push_back({sp::MountKind::Tmpfs, "", std::string(luban::subos::policy::kClipboardBridgeDir)});
        s.env["XLINGS_CLIPBOARD_BRIDGE"] = std::string(luban::subos::policy::kClipboardBridgeDir);
        s.env["PATH"] = std::string(luban::subos::policy::kClipboardBridgeDir) + ":" + s.env["PATH"];
    }
    return s;
}

std::vector<std::string> launch_argv(const sp::SandboxSpec& s, const std::string& self) {
    switch (s.backend) {
    // No command starts it: luban.subos.confine does, within its places. An argv here would run unheld.
    case sp::Backend::Openkal: return {};
    case sp::Backend::Bwrap: return provider::bwrap_argv(s);
    case sp::Backend::Agreed: {
        if (s.argv.empty()) return {};
        auto argv = s.argv;
        argv[0] = self;
        return argv;
    }
    default: return {};
    }
}

}  // namespace luban::subos::backend
