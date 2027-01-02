module luban.subos.confine;

import std;
import luban.platform;
import nlohmann.json;
import mcpplibs.os;

namespace luban::subos::confine {

namespace {

// The first process the backend started, which is in the namespaces it made (Linux: the children
// the system lists for the backend's main thread).
std::optional<std::uint64_t> first_child(std::uint64_t backend) {
    std::ifstream in(std::format("/proc/{}/task/{}/children", backend, backend));
    std::uint64_t child = 0;
    if (in >> child && child > 0) return child;
    return std::nullopt;
}

std::optional<std::filesystem::path> program_of(const std::string& name,
                                                const std::vector<std::pair<std::string, std::string>>& env) {
    if (os::fs::names_a_place(name)) return os::fs::from_utf8(name);
    std::string path;
    for (const auto& [k, v] : env)
        if (k == "PATH") path = v;
    return os::env::find_executable(name, path);
}

// pasta joins the network `inside` is in, whoever made it, named by the user namespace that owns it: the
// program is in a second one where its sandbox has one (openkal's always, bwrap's where nothing inside may
// make more), and from there that network is another's. It returns once the network is up, and stays in the
// background.
std::expected<void, std::string> join_network(const Nat& nat, std::uint64_t inside,
                                              const std::vector<std::pair<std::string, std::string>>& env,
                                              std::chrono::milliseconds within) {
    const auto owner = luban::platform::stream_of_descriptor(luban::platform::network_owner(inside));
    if (!owner) return std::unexpected("the sandbox has no network of its own for pasta to join");
    const auto program = nat.pasta.empty() ? std::nullopt : program_of(nat.pasta.front(), env);
    if (!program) return std::unexpected("pasta is not found");
    os::process::spawn_options p;
    p.program = *program;
    p.args.assign(nat.pasta.begin() + 1, nat.pasta.end());
    // The namespace is its input: what this program holds open is not pasta's to open where pasta has fewer
    // rights, as it does for an administrator.
    p.args.insert(p.args.end(), {"--userns", "/proc/self/fd/0", std::to_string(inside)});
    p.out = p.err = os::process::stdio::null;
    p.in_stream = &owner;
    // What it says is asked for only where it fails: in the background it has let go of its error stream.
    auto said = os::channel::stream::pipe();
    if (said) p.err_stream = &said->second;
    auto pasta = os::process::process::spawn(p);
    if (said) said->second.close();
    if (!pasta) return std::unexpected("pasta could not be started: " + pasta.error().message());
    const auto joined = pasta->wait_for(within);
    if (!joined || !*joined) {
        pasta->kill();
        return std::unexpected("pasta did not join the namespace's network in time");
    }
    if ((*joined)->success()) return {};
    std::string text;
    while (said) {
        auto more = said->first.read();
        if (!more || more->empty()) break;
        text += *more;
    }
    text.erase(text.find_last_not_of('\n') + 1);
    const auto reason = text.empty() ? std::format("exit {}", (*joined)->shell_code()) : text.substr(text.rfind('\n') + 1);
    return std::unexpected(std::format("pasta could not join the namespace's network: {}", reason));
}

// The same start by another program, with this program's streams.
std::expected<os::process::exit_status, std::string> run_by_starter(const std::vector<std::string>& argv,
                                                                    const std::vector<std::pair<std::string, std::string>>& env) {
    os::process::spawn_options o;
    o.program = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    o.clear_env = true;
    for (const auto& [k, v] : env) o.env.emplace_back(k, v);
    o.in = o.out = o.err = os::process::stdio::inherit;
    o.bound_lifetime = true;
    auto spawned = os::process::process::spawn(o);
    if (!spawned) return std::unexpected(std::format("{} could not be started: {}", argv.front(), spawned.error().message()));
    auto status = spawned->wait();
    if (!status) return std::unexpected(std::format("{} could not be waited for: {}", argv.front(), status.error().message()));
    return *status;
}

}  // namespace

Unit::Unit(os::process::process backend) : held_by_(std::move(backend)) {}
Unit::Unit(held::Unit unit) : held_by_(std::move(unit)) {}
Unit::Unit(Starter starter) : held_by_(std::move(starter)) {}

// What it started is no child of this program's, and a program that is ended by force ends nothing: it is asked first.
void Starter::kill() {
    if (!starter.valid()) return;
    starter.terminate();
    if (const auto ended = starter.wait_for(std::chrono::seconds(2)); !ended || !*ended) starter.end_unit();
}

std::uint64_t Unit::id() const {
    return std::visit([](const auto& unit) -> std::uint64_t { return unit.id(); }, held_by_);
}

os::result<os::process::exit_status> Unit::wait() {
    return std::visit([](auto& unit) { return unit.wait(); }, held_by_);
}

os::result<std::optional<os::process::exit_status>> Unit::try_wait() {
    return std::visit([](auto& unit) { return unit.try_wait(); }, held_by_);
}

void Unit::terminate() {
    std::visit([](auto& unit) { static_cast<void>(unit.terminate()); }, held_by_);
}

void Unit::kill() {
    std::visit([](auto& unit) { static_cast<void>(unit.kill()); }, held_by_);
}

void Unit::end_unit() {
    if (auto* held = std::get_if<held::Unit>(&held_by_)) return held->kill();
    if (auto* held = std::get_if<Starter>(&held_by_)) return held->kill();
    if (auto& process = std::get<os::process::process>(held_by_); process.valid()) process.end_unit();
}

Started::Started(os::channel::endpoint channel, Unit unit) : channel_(std::move(channel)), unit_(std::move(unit)) {}

Started::~Started() { unit_.end_unit(); }

std::expected<Started, std::string> start(Start s) {
    if (s.argv.empty() || s.argv.front().empty()) return std::unexpected("nothing to start");
    if (s.nat && os::host() != os::platform::linux) return std::unexpected("a namespace's network is joined on Linux only");
    if (s.nat && s.within && s.within->network) return std::unexpected("the system's network is joined by nobody");
    // Held by another program: that is the backend then, and its own unit ends what it started.
    const bool by_starter = s.within && !s.within->through.empty();
    if (by_starter) {
        if (s.nat) return std::unexpected("there is no namespace here whose network could be joined");
        s.argv = held::held_by(*s.within, /*channel=*/true, s.argv);
        s.within.reset();
    }
    auto ends = os::channel::endpoint::pair();
    if (!ends) return std::unexpected("no channel: " + ends.error().message());
    auto& [mine, theirs] = *ends;

    const auto by_its_backend = [&]() -> std::expected<Unit, std::string> {
        auto program = program_of(s.argv.front(), s.env);
        if (!program) return std::unexpected("it is not found");
        os::process::spawn_options o;
        o.program = *program;
        o.args.assign(s.argv.begin() + 1, s.argv.end());
        o.clear_env = true;
        for (auto& [k, v] : s.env) o.env.emplace_back(k, v);
        o.out = s.out;
        o.err = s.err;
        o.input_channel = &theirs;
        o.own_unit = true;
        o.bound_lifetime = s.bound;
        auto spawned = os::process::process::spawn(o);
        if (!spawned) return std::unexpected(spawned.error().message());
        return by_starter ? Unit(Starter{std::move(*spawned)}) : Unit(std::move(*spawned));
    };
    auto backend = s.within ? held::Unit::start(*s.within, s.argv, s.env, &theirs).transform([](held::Unit&& unit) { return Unit(std::move(unit)); })
                            : by_its_backend();
    theirs.close();
    if (!backend) return std::unexpected(std::format("{} could not be started: {}", s.argv.front(), backend.error()));

    // The program arrives, or the unit is ended when it has not within the setup time (its channel
    // then closes, and the wait below ends).
    std::mutex m;
    std::condition_variable cv;
    bool settled = false, late = false;
    std::jthread watch([&] {
        std::unique_lock lock(m);
        if (!cv.wait_for(lock, s.setup, [&] { return settled; })) {
            late = true;
            backend->end_unit();
        }
    });
    const auto settle = [&] {
        {
            std::lock_guard lock(m);
            settled = true;
        }
        cv.notify_all();
        watch.join();
    };
    auto first = mine.receive();
    if (!first || first->bytes != kArrived) {
        settle();
        backend->end_unit();
        if (late) return std::unexpected(std::format("the confined program did not arrive within {}", s.setup));
        return std::unexpected(first ? std::string("the confined program said something else first")
                                     : "the confined program ended before it arrived");
    }
    if (s.nat) {
        // What openkal holds is the program itself; a backend's program is its first child.
        const auto inside = s.within ? std::optional(backend->id()) : first_child(backend->id());
        const auto joined = inside ? join_network(*s.nat, *inside, s.env, s.setup)
                                   : std::unexpected(std::string("the backend started nothing in its namespace"));
        if (!joined) {
            settle();
            backend->end_unit();
            return std::unexpected(joined.error());
        }
    }
    settle();
    if (late) return std::unexpected(std::format("the confined program was not let go on within {}", s.setup));
    std::vector<const os::channel::endpoint*> channels;
    std::vector<const os::channel::stream*> streams;
    for (const auto& h : s.carry_channels) channels.push_back(&h);
    for (const auto& h : s.carry_streams) streams.push_back(&h);
    if (auto sent = mine.send(kGo, channels, streams); !sent) {
        backend->end_unit();
        return std::unexpected("the confined program could not be let go on: " + sent.error().message());
    }
    for (auto& h : s.carry_channels) h.close();
    for (auto& h : s.carry_streams) h.close();
    return Started(std::move(mine), std::move(*backend));
}

std::expected<os::process::exit_status, std::string> run(const Within& within, const std::vector<std::string>& argv,
                                                         const std::vector<std::pair<std::string, std::string>>& env) {
    if (!within.through.empty()) return run_by_starter(held::held_by(within, /*channel=*/false, argv), env);
    auto unit = held::Unit::start(within, argv, env);
    if (!unit) return std::unexpected(std::format("{} could not be started: {}", argv.empty() ? "nothing" : argv.front(), unit.error()));
    auto status = unit->wait();
    // What the program left running goes with it.
    unit->kill();
    if (!status) return std::unexpected(std::format("{} could not be waited for: {}", argv.front(), status.error().message()));
    return *status;
}

std::expected<Arrived, std::string> arrive() {
    auto channel = os::channel::endpoint::from_input();
    if (!channel) return std::unexpected("no channel at this program's input: " + channel.error().message());
    if (auto sent = channel->send(kArrived); !sent) return std::unexpected("cannot say it arrived: " + sent.error().message());
    auto go = channel->receive();
    if (!go) return std::unexpected("its starter went away: " + go.error().message());
    if (go->bytes != kGo) return std::unexpected("its starter did not let it go on: " + go->bytes);
    return Arrived{std::move(*channel), std::move(go->channels), std::move(go->streams)};
}

}  // namespace luban::subos::confine
