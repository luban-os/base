module luban.subos.kit;

import std;
import mcpplibs.os;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.policy;
import luban.subos.spec;
import luban.subos.backend;
import luban.subos.confine;
import luban.subos.backend.provider;
import luban.subos.door;

namespace luban::subos::kit {

namespace os = mcpplibs::os;

std::expected<Prepared, spec::Refusal> prepare(const policy::Policy& policy, const HomeView& home,
                                               const caps::Caps& caps, const spec::Request& request,
                                               const std::string& self) {
    auto compiled = backend::compile(policy, home, caps, request);
    if (!compiled) return std::unexpected(compiled.error());
    Prepared out{.spec = std::move(*compiled)};
    out.argv = out.spec.backend == spec::Backend::Openkal ? out.spec.argv : backend::launch_argv(out.spec, self);
    out.env = backend::provider::process_env(out.spec, request.host_env);
    return out;
}

std::optional<std::string> inside(const std::map<std::string, std::string>& env) {
    const auto it = env.find(std::string(spec::kEnvironmentVariable));
    if (it == env.end() || it->second.empty()) return std::nullopt;
    return it->second;
}

std::expected<Prepared, spec::Refusal> prepare(const Environment& environment, const HomeView& home,
                                               const caps::Caps& caps, std::vector<std::string> argv,
                                               std::string cwd, std::map<std::string, std::string> env) {
    const auto refuse = [](std::string dimension, std::string reason, std::string fix) {
        return std::unexpected(spec::Refusal{.missing = {{std::move(dimension), std::move(reason), std::move(fix),
                                                          policy::Need::Must}}});
    };
    // Kernel-enforced or not at all: a start that is told what is its own is not held.
    if (caps.platform != "linux")
        return refuse("backend", std::format("a declared isolation needs a kernel boundary, and {} has none here",
                                             caps.platform),
                      "take [policy] out of the declaration on this system, or run it on Linux");
    if (!caps.openkal && !(caps.bwrap && caps.bwrap->usable) && !caps.openkal_fix.empty())
        return refuse("backend", "nothing here holds a program: " + caps.openkal_missing, caps.openkal_fix);
    if (!caps.openkal && !caps.bwrap)
        return refuse("backend", "nothing here holds a program: " + caps.openkal_missing, "xlings self doctor --isolation --fix");
    if (!caps.openkal && !caps.bwrap->usable)
        return refuse("backend", "bwrap cannot make a sandbox here: " +
                                     caps.bwrap->probe_output.substr(0, caps.bwrap->probe_output.find('\n')),
                      "xlings self doctor --isolation --fix");

    // Its own /home, /tmp and identity files, made before the start.
    const auto ids = door::user_ids();
    const std::string user = "user";
    std::error_code ec;
    for (const auto* dir : {"home", "tmp", "etc"}) fs::create_directories(environment.state / dir, ec);
    fs::create_directories(environment.state / "home" / user, ec);
    const auto write = [&](std::string_view file, std::string text) {
        std::ofstream out(environment.state / "etc" / file, std::ios::binary | std::ios::trunc);
        out << text;
        return static_cast<bool>(out);
    };
    if (!write("passwd", std::format("{}:x:{}:{}::/home/{}:/bin/sh\n", user, ids.uid, ids.gid, user)) ||
        !write("group", std::format("{}:x:{}:\n", user, ids.gid)) ||
        !write("hosts", "127.0.0.1 localhost\n::1 localhost\n") ||
        !write("nsswitch.conf", "passwd: files\ngroup: files\nhosts: files dns\n"))
        return refuse("state", std::format("{} cannot be written: the environment's own files are kept there",
                                           (environment.state / "etc").string()),
                      "make it writable, or run `xlings install` in the scope again");

    const auto& intent = environment.intent;
    auto p = policy::preset(intent.preset);
    for (const auto& grant : intent.grants)
        if (!p.grants_allowed.contains(grant))
            return refuse("grant", std::format("{} is not a grant the {} preset allows", grant, policy::to_string(intent.preset)),
                          "xlings subos info");
    p.net = intent.net;
    p.proxy = intent.proxy;
    p.env_inherit = true;
    p.grants = intent.grants;
    p.no_degrade = intent.no_degrade;
    for (const auto* dimension : {"fs", "pid", "net"}) p.needs[dimension] = policy::Need::Must;
    p.mounts = intent.mounts;
    for (const auto& path : intent.keep)
        if (fs::exists(path, ec)) p.mounts.push_back({.src = path.generic_string(), .dst = {}, .rw = false, .mode_given = true});

    spec::Request request{.instance = environment.name,
                          .instance_dir = environment.state,
                          .user = user,
                          .argv = std::move(argv),
                          .host_env = std::move(env),
                          .cwd = std::move(cwd),
                          .environment = true};
    // Openkal, or bwrap where that holds not all of it: both are the kernel's boundary, and neither is
    // taken for less.
    request.kernel_only = true;
    request.grants = intent.grants;
    request.gpu_nodes = intent.gpu_nodes;
    request.gpu_views = intent.gpu_views;
    request.gpu_absent = intent.gpu_absent;
    auto prepared = prepare(p, home, caps, request);
    if (prepared) prepared->state = environment.state;
    return prepared;
}

namespace {

// A directory of one start's own, gone when it is over.
struct Own {
    fs::path path;
    explicit Own(const fs::path& beside) {
        std::random_device random;
        path = beside / std::format("view-{:x}{:x}", random(), random());
        std::error_code ec;
        fs::create_directories(path, ec);
    }
    Own(const Own&) = delete;
    ~Own() { std::error_code ec; fs::remove_all(path, ec); }
};

}  // namespace

std::expected<int, std::string> run(const Prepared& prepared) {
    if (prepared.argv.empty()) return std::unexpected("nothing to start");
    std::string path;
    if (const auto it = prepared.env.find("PATH"); it != prepared.env.end()) path = it->second;
    const auto& first = prepared.argv.front();
    const auto program = os::fs::names_a_place(first) ? std::optional(os::fs::from_utf8(first))
                                                      : os::env::find_executable(first, path);
    if (!program) return std::unexpected(std::format("{} is not found", first));
    if (prepared.spec.backend == spec::Backend::Openkal) {
        const Own own(prepared.state);
        auto within = confine::within(prepared.spec, own.path);
        if (!within) return std::unexpected("cannot lay out what the program finds: " + within.error());
        auto argv = prepared.argv;
        argv.front() = program->string();
        auto status = confine::run(*within, argv, {prepared.env.begin(), prepared.env.end()});
        if (!status) return std::unexpected(status.error());
        return status->shell_code();
    }
    os::process::spawn_options o;
    o.program = *program;
    o.args.assign(prepared.argv.begin() + 1, prepared.argv.end());
    o.clear_env = true;
    for (const auto& [k, v] : prepared.env) o.env.emplace_back(k, v);
    o.in = o.out = o.err = os::process::stdio::inherit;
    o.bound_lifetime = true;
    auto started = os::process::process::spawn(o);
    if (!started) return std::unexpected(std::format("{} could not be started: {}", first, started.error().message()));
    auto status = started->wait();
    if (!status) return std::unexpected(std::format("{} could not be waited for: {}", first, status.error().message()));
    return status->shell_code();
}

}  // namespace luban::subos::kit
