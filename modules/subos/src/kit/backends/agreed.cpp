module luban.subos.backend.agreed;

import std;
import luban.subos.backend.implementation;
import luban.subos.backend.common;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.intent;
import luban.subos.policy;
import luban.subos.spec;

namespace luban::subos::backend::backends {

using common::posix;

// A START THAT NOTHING HOLDS, on every system the same: the program is told by its environment what is its own -- a home, a
// directory for what is temporary, the commands of the environment -- and finds all else where it is.
Implementation agreed() {
    Implementation impl;
    impl.backend = sp::Backend::Agreed;
    impl.name = "agreed";
    impl.available = [](const Caps&, const in::Intent& i, fs::path&) -> std::optional<sp::Unmet> {
        if (i.persist != sp::Persist::All)
            return sp::Unmet{"persist", "keeping nothing of a session needs a start that is held", "", luban::subos::policy::Need::Must};
        if (i.storage != sp::Storage::Shared)
            return sp::Unmet{"storage", std::string(sp::to_string(i.storage)) + " storage needs a start that is held", "", luban::subos::policy::Need::Must};
        return std::nullopt;
    };
    impl.view = [](const in::Intent&, const HomeView&, sp::SandboxSpec&) -> std::optional<sp::Unmet> { return std::nullopt; };
    impl.processes = [](const in::Intent&, sp::SandboxSpec&) {};
    impl.finish = [](const in::Intent& i, const HomeView& home, const Caps& caps,
                     const std::map<std::string, std::string>& grant_env, sp::SandboxSpec& s) {
        const bool windows = caps.platform == "windows";
        auto native = [&](const fs::path& p) { return windows ? p.string() : posix(p); };
        const auto own_home = native(i.instance_dir / "home" / i.id.login);
        const auto own_tmp = native(i.instance_dir / "tmp");
        for (auto& [k, v] : grant_env) s.env[k] = v;
        if (windows) {
            s.env["USERPROFILE"] = own_home;
            s.env["APPDATA"] = own_home + "\\AppData\\Roaming";
            s.env["LOCALAPPDATA"] = own_home + "\\AppData\\Local";
            s.env["TEMP"] = own_tmp;
            s.env["TMP"] = own_tmp;
            s.env["XDG_CONFIG_HOME"] = own_home + "\\.config";
            s.env["XDG_DATA_HOME"] = own_home + "\\.local\\share";
            s.env["XDG_CACHE_HOME"] = own_home + "\\.cache";
        } else {
            s.env["HOME"] = own_home;
            s.env["TMPDIR"] = own_tmp;
            s.env["XDG_CONFIG_HOME"] = own_home + "/.config";
            s.env["XDG_DATA_HOME"] = own_home + "/.local/share";
            s.env["XDG_CACHE_HOME"] = own_home + "/.cache";
            s.env["XDG_STATE_HOME"] = own_home + "/.local/state";
            if (caps.platform == "linux") {
                s.env["XLINGS_HOME"] = posix(home.home);
                s.env["PATH"] = common::view_path(home, own_home, i.instance);
            }
            if (s.clear_env) {
                s.env["USER"] = i.id.user;
                s.env["LOGNAME"] = i.id.user;
                s.env["SHELL"] = i.shell;
            }
        }
        s.cwd = own_home;
        s.argv = i.argv;
        if (caps.platform == "linux" && s.argv.empty()) {
            s.argv = {i.shell};
            if (i.interactive) s.argv.push_back("-i");
        }
        common::proxy_env(s);
    };
    impl.gates = [](const Caps& c) -> std::vector<GateClaim> {
        if (c.openkal || (c.bwrap && c.bwrap->usable)) return {};
        return {{"FsGate", true, Enforced::Advisory, "a home and a temporary directory of its own, told by the environment", c.openkal_fix},
                {"IdentityShim", true, Enforced::Advisory, "environment only", ""}};
    };
    return impl;
}

}  // namespace luban::subos::backend::backends
