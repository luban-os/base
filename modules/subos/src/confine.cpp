module luban.subos.confine;

import std;
import mcpplibs.os;
import luban.platform;
import luban.subos.core;
import luban.subos.places;
import luban.subos.spec;
import openkal.fs;
import openkal.process;

namespace luban::subos::confine {

namespace core = luban::subos;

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

}  // namespace

// Either of the two that hold a confined program: a backend's process, or an environment openkal holds.
struct Unit::State {
    std::optional<os::process::process> process;
    std::optional<core::Unit> held;
    std::atomic<bool> asked { false };    // told by one thread, while another waits
};

namespace {

os::error said(const core::Failure& failure) { return {.code = os::errc::io, .context = failure.what}; }

// As a backend's own end is told: what was asked to end ended by that request.
os::process::exit_status ended(const core::Exit& exit, bool asked) {
    const bool returned = exit.how == core::Exit::How::returned;
    return {.code = asked && !returned ? luban::platform::sig::terminate : exit.status, .by_environment = !returned};
}

std::string all_of(const std::vector<core::Problem>& problems) {
    std::string out;
    for (const auto& p : problems) out += std::format("{}{} {}", out.empty() ? "" : "; ", p.where, p.what);
    return out;
}

// A directory held open for a start.
class Directory {
public:
    static std::expected<Directory, std::string> open(const std::filesystem::path& path) {
        const auto name = path.string();
        const auto at = kal::fs::locate(name.data(), name.size());
        const std::string rest = at.rest == name.size() ? "." : name.substr(at.rest);
        Directory out;
        if (at.base.h == 0 || kal_fs_open_dir(at.base, rest.data(), rest.size(), &out.handle_) != kal_ok)
            return std::unexpected(std::format("{} cannot be opened as a directory", name));
        return out;
    }
    Directory(Directory&& other) noexcept : handle_(std::exchange(other.handle_, kal_dir{})) {}
    Directory& operator=(Directory&&) = delete;
    ~Directory() { if (handle_.h != 0) kal::fs::close(handle_); }
    kal_dir get() const { return handle_; }

private:
    Directory() = default;
    kal_dir handle_{};
};

core::Environment environment_of(const Within& within) {
    // Of its own root, which is a place like the others.
    auto e = *core::preset("system");
    e.network = within.network ? core::Network::all : core::Network::none;
    for (const auto& place : within.places)
        e.places.push_back({.at = place.at, .from = "host:" + place.from.generic_string(), .write = place.write});
    return e;
}

}  // namespace

std::string cannot_hold() {
    static const std::string answer = [] {
        const auto planned = core::plan(environment_of({.places = {{.at = "/", .from = "/", .write = false}}}), core::abilities());
        return planned ? std::string{} : all_of(planned.error());
    }();
    return answer;
}

std::expected<Within, std::string> within(const spec::SandboxSpec& sandbox, const std::filesystem::path& own) {
    auto laid = places::lay_out(sandbox.mounts, own);
    if (!laid) return std::unexpected(laid.error());
    return Within{.places = std::move(*laid), .network = !sandbox.unshare_net, .work = sandbox.cwd.generic_string()};
}

Unit::Unit(std::unique_ptr<State> state) : state_(std::move(state)) {}
Unit::Unit(os::process::process backend) : state_(std::make_unique<State>(std::move(backend))) {}
Unit::Unit(Unit&&) noexcept = default;
Unit& Unit::operator=(Unit&&) noexcept = default;
Unit::~Unit() = default;

std::uint64_t Unit::id() const {
    if (state_->process) return state_->process->id();
    const auto members = state_->held->members();
    return members && !members->programs.empty() ? members->programs.front().id : 0;
}

os::result<os::process::exit_status> Unit::wait() {
    if (state_->process) return state_->process->wait();
    return state_->held->wait().transform([&](const core::Exit& exit) { return ended(exit, state_->asked); }).transform_error(said);
}

os::result<std::optional<os::process::exit_status>> Unit::try_wait() {
    if (state_->process) return state_->process->try_wait();
    return state_->held->wait(std::chrono::nanoseconds{0})
        .transform([&](const std::optional<core::Exit>& exit) {
            return exit.transform([&](const core::Exit& e) { return ended(e, state_->asked); });
        }).transform_error(said);
}

void Unit::terminate() {
    if (state_->process) return static_cast<void>(state_->process->terminate());
    // A backend that is asked ends, and all it holds with it. The first program of a unit openkal holds
    // may take the request over and go on (session-init lets Ctrl-C go): the unit is ended.
    state_->asked = true;
    static_cast<void>(state_->held->stop());
}

void Unit::kill() {
    if (state_->process) return static_cast<void>(state_->process->kill());
    static_cast<void>(state_->held->stop());
}

void Unit::end_unit() {
    if (!state_) return;
    if (state_->process) {
        if (state_->process->valid()) state_->process->end_unit();
        return;
    }
    static_cast<void>(state_->held->stop());
}

Started::Started(os::channel::endpoint channel, Unit unit) : channel_(std::move(channel)), unit_(std::move(unit)) {}

Started::~Started() { unit_.end_unit(); }

// The start openkal holds: its places opened, the plan made, the program started with `input` as its input.
struct Holding {
    static std::expected<Unit, std::string> start(const Within& within, const std::vector<std::string>& argv,
                                                  const std::vector<std::pair<std::string, std::string>>& env, core::Streams streams) {
        auto planned = core::plan(environment_of(within), core::abilities());
        if (!planned) return std::unexpected(all_of(planned.error()));
        std::vector<Directory> directories;
        std::vector<core::Given> given;
        for (const auto& place : within.places) {
            auto directory = Directory::open(place.from);
            if (!directory) return std::unexpected(directory.error());
            given.push_back({place.at, directory->get()});
            directories.push_back(std::move(*directory));
        }
        auto running = core::Running::open(std::move(*planned), std::move(given));
        if (!running) return std::unexpected(all_of(running.error()));
        core::Program program{.path = places::named_in(within.places, argv.front()), .arguments = argv, .variables = {}, .work = within.work};
        for (const auto& [name, value] : env) program.variables.push_back(std::format("{}={}", name, value));
        auto unit = running->start(program, streams);
        if (!unit) return std::unexpected(unit.error().what);
        return Unit(std::make_unique<Unit::State>(std::nullopt, std::move(*unit)));
    }
};

std::expected<Started, std::string> start(Start s) {
    if (s.argv.empty() || s.argv.front().empty()) return std::unexpected("nothing to start");
    if (s.nat && os::host() != os::platform::linux) return std::unexpected("a namespace's network is joined on Linux only");
    if (s.nat && s.within) return std::unexpected("the network of a start openkal holds is its own or the system's");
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
        return Unit(std::move(*spawned));
    };
    auto backend = s.within ? Holding::start(*s.within, s.argv, s.env, {.in = kal_stream{os::channel::detail::stream_of(theirs)}})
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
        const auto inside = first_child(backend->id());
        if (!inside) {
            settle();
            backend->end_unit();
            return std::unexpected("the backend started nothing in its namespace");
        }
        auto argv = s.nat->pasta;
        argv.push_back(std::to_string(*inside));
        auto pasta_program = argv.empty() ? std::nullopt : program_of(argv.front(), s.env);
        if (!pasta_program) {
            settle();
            backend->end_unit();
            return std::unexpected("pasta is not found");
        }
        os::process::spawn_options p;
        p.program = *pasta_program;
        p.args.assign(argv.begin() + 1, argv.end());
        p.in = p.out = p.err = os::process::stdio::null;
        // pasta returns once the namespace's network is up, and stays in the background.
        std::string failed;
        if (auto pasta = os::process::process::spawn(p); !pasta) {
            failed = "pasta could not be started: " + pasta.error().message();
        } else if (auto joined = pasta->wait_for(s.setup); !joined || !*joined) {
            pasta->kill();
            failed = "pasta did not join the namespace's network in time";
        } else if (!(*joined)->success()) {
            failed = std::format("pasta could not join the namespace's network (exit {})", (*joined)->shell_code());
        }
        if (!failed.empty()) {
            settle();
            backend->end_unit();
            return std::unexpected(failed);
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
    if (argv.empty()) return std::unexpected("nothing to start");
    auto unit = Holding::start(within, argv, env, {});
    if (!unit) return std::unexpected(std::format("{} could not be started: {}", argv.front(), unit.error()));
    auto status = unit->wait();
    // What the program left running goes with it.
    unit->end_unit();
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
