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

namespace {

using nlohmann::json;

std::string said(const json& value) { return value.is_null() ? std::string{} : value.is_string() ? value.get<std::string>() : value.dump(); }

// How much of a path of the host a mount gives: nothing, reading, writing (a device too).
int gives(std::string_view kind) { return kind == "bind" || kind == "dev-bind" ? 2 : kind == "ro-bind" || kind == "tmp-overlay" ? 1 : 0; }

struct Mount {
    std::string kind, src, dst;
    bool operator==(const Mount&) const = default;
    std::string text() const { return src.empty() ? std::format("{} {}", kind, dst) : src == dst ? std::format("{} {}", kind, src) : std::format("{} {} at {}", kind, src, dst); }
};

std::vector<Mount> mounts_of(const json& described) {
    std::vector<Mount> out;
    for (const auto& m : described.value("mounts", json::array()))
        out.push_back({m.value("kind", ""), m.value("src", ""), m.value("dst", "")});
    return out;
}

bool lies_in(std::string_view path, std::span<const std::filesystem::path> dirs) {
    return std::ranges::any_of(dirs, [&](const auto& dir) {
        auto at = dir.generic_string();
        if (!at.ends_with('/')) at += '/';
        return path.starts_with(at);
    });
}

void of_mounts(std::vector<Difference>& out, const json& running, const json& asked, std::span<const std::filesystem::path> tools) {
    const auto has = mounts_of(running), wants = mounts_of(asked);
    const auto one_at = [](const std::vector<Mount>& among, const std::string& dst) {
        const auto it = std::ranges::find(among, dst, &Mount::dst);
        return it == among.end() ? std::string{} : it->text();
    };
    for (const auto& m : has) {
        if (std::ranges::contains(wants, m)) continue;
        // More is open where it gives a path of the host that is not asked for, or gives more of it.
        const auto right = gives(m.kind);
        const bool granted = right == 0 || std::ranges::any_of(wants, [&](const Mount& w) { return w.src == m.src && gives(w.kind) >= right; });
        const bool tool = right == 1 && lies_in(m.src, tools);
        out.push_back({"mount", m.text(), one_at(wants, m.dst), !granted && !tool});
    }
    for (const auto& w : wants) {
        if (std::ranges::contains(has, w)) continue;
        // What hides a place and is not there leaves it open; what gives one and is not there gives less.
        const bool hides = gives(w.kind) == 0 && w.kind != "proc" && w.kind != "dev";
        const auto instead = std::ranges::find(out, w.text(), &Difference::asked);
        if (instead == out.end()) out.push_back({"mount", {}, w.text(), hides});
        else instead->weaker = instead->weaker || hides;
    }
    // One mount lies over another by their order.
    const auto common = [](const std::vector<Mount>& of, const std::vector<Mount>& with) {
        return of | std::views::filter([&](const Mount& m) { return std::ranges::contains(with, m); }) | std::ranges::to<std::vector>();
    };
    if (common(has, wants) != common(wants, has)) out.push_back({"mounts", "in another order", {}, true});
}

// From the one that reaches nothing to the system's own.
int reaches(const json& d) {
    const auto net = d.value("net", json::object());
    if (net.value("mode", "") == "proxy") return 1;
    if (net.value("mode", "") == "nat") return net.value("host_loopback", false) ? 3 : 2;
    return d.value("unshare", json::object()).value("net", false) ? 0 : 4;
}
std::string network_of(const json& d) { return d.contains("net") ? said(d.at("net")) : reaches(d) == 0 ? "none" : "the system's"; }

}  // namespace

std::vector<Difference> differences(const json& running, const json& asked, std::span<const std::filesystem::path> tools) {
    if (!running.is_object() || !asked.is_object()) return {{"isolation", said(running), said(asked), true}};
    std::vector<Difference> out;
    const auto level = [](const json& d) {
        const auto backend = spec::backend_named(d.value("backend", ""));
        return backend ? of({.backend = *backend, .unshare_pid = d.value("unshare", json::object()).value("pid", false)}).boundary : Boundary::Agreed;
    };
    const bool another = running.value("backend", "") != asked.value("backend", "");
    if (another)
        out.push_back({"boundary", running.value("backend", ""), asked.value("backend", ""), level(running) < level(asked)});
    // Where the exit or a port is another one the network is another, whichever reaches more.
    if (network_of(running) != network_of(asked))
        out.push_back({"network", network_of(running), network_of(asked), reaches(running) >= reaches(asked)});
    const auto apart = running.value("unshare", json::object()), wanted = asked.value("unshare", json::object());
    for (auto it = wanted.begin(); it != wanted.end(); ++it)
        if (const auto has = apart.value(it.key(), json()); it.key() != "net" && has != *it)
            out.push_back({"unshare." + it.key(), said(has), said(*it), *it == json(true)});
    of_mounts(out, running, asked, tools);

    static constexpr std::array kTold{"backend", "net", "unshare", "mounts", "argv", "env", "cwd", "degraded"};
    // Each of these holds something back where it is true.
    static constexpr std::array kHolds{"disable_userns", "die_with_parent", "new_session", "block_tiocsti", "clear_env"};
    std::set<std::string> names;
    for (const auto* d : {&running, &asked}) for (auto it = d->begin(); it != d->end(); ++it) names.insert(it.key());
    for (const auto& name : names) {
        if (std::ranges::contains(kTold, name)) continue;
        const auto has = running.value(name, json()), want = asked.value(name, json());
        if (has == want || (name == "landlock_rw" && another)) continue;    // the fence's own, and `boundary` says that it is one
        const bool weaker = std::ranges::contains(kHolds, name) ? want == json(true)
            : name == "landlock_rw" ? std::ranges::any_of(has, [&](const json& dir) { return !std::ranges::contains(want, dir); })
                                    : name != "hostname";
        out.push_back({name, said(has), said(want), weaker});
    }
    return out;
}

nlohmann::json to_json(const Held& held) {
    nlohmann::json out{{"boundary", std::string(to_string(held.boundary))}, {"held", held.by_kernel}, {"otherwise", nlohmann::json::array()}};
    for (const auto& u : held.otherwise)
        out["otherwise"].push_back({{"dimension", u.dimension}, {"reason", u.reason}, {"fix", u.fix}});
    return out;
}

}  // namespace luban::subos::boundary
