module luban.subos.held;

import std;
import mcpplibs.os;
import nlohmann.json;
import luban.platform;
import luban.subos.core;
import luban.subos.places;
import luban.subos.spec;
import openkal.fs;
import openkal.process;

namespace luban::subos::held {

namespace core = luban::subos;

struct Unit::State {
    core::Unit held;
    std::atomic<bool> asked { false };    // told by one thread, while another waits
};

namespace {

os::error said(const core::Failure& failure) { return {.code = os::errc::io, .context = failure.what}; }

// SIGTERM, which a shell tells as 143: the number of an end by request, in an image as in a program of the system.
constexpr int kByRequest = 15;

// As a backend's own end is told: what was asked to end ended by that request.
os::process::exit_status ended(const core::Exit& exit, bool asked) {
    const bool returned = exit.how == core::Exit::How::returned;
    return {.code = asked && !returned ? kByRequest : exit.status, .by_environment = !returned};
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
    // Of its own root, which is a place like the others, and held by the kernel: the preset is content with less, and
    // what this backend starts is told as held.
    auto e = *core::preset("system");
    e.isolation = core::Isolation::kernel;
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
    auto followed = sandbox.through.empty() ? std::vector<places::Followed>{} : places::by_parts(*laid, own);
    return Within{.places = std::move(*laid), .network = !sandbox.unshare_net, .work = sandbox.cwd.generic_string(), .through = sandbox.through, .followed = std::move(followed)};
}

nlohmann::json to_json(const Within& within) {
    auto places = nlohmann::json::array();
    for (const auto& p : within.places) places.push_back({{"at", p.at}, {"from", p.from.generic_string()}, {"write", p.write}});
    nlohmann::json out{{"places", std::move(places)}, {"network", within.network}, {"work", within.work}};
    if (!within.through.empty()) out["through"] = within.through;
    for (const auto& f : within.followed) out["followed"].push_back({{"from", f.from.generic_string()}, {"at", f.at.generic_string()}});
    return out;
}

Within within_from_json(const nlohmann::json& j) {
    Within within{.network = j.at("network").get<bool>(), .work = j.at("work").get<std::string>()};
    for (const auto& p : j.at("places"))
        within.places.push_back({p.at("at").get<std::string>(), p.at("from").get<std::string>(), p.at("write").get<bool>()});
    if (const auto it = j.find("through"); it != j.end()) within.through = it->get<std::vector<std::string>>();
    for (const auto& f : j.value("followed", nlohmann::json::array())) within.followed.push_back({f.at("from").get<std::string>(), f.at("at").get<std::string>()});
    return within;
}

namespace {
constexpr std::string_view kChannel = "channel", kStreams = "streams";
constexpr int kNotStarted = 125;
}  // namespace

std::vector<std::string> held_by(const Within& within, bool channel, const std::vector<std::string>& argv) {
    auto own = within;
    own.through.clear();
    own.followed.clear();
    auto out = within.through;
    out.insert(out.end(), {std::string(kHeldWord), to_json(own).dump(), std::string(channel ? kChannel : kStreams)});
    out.insert(out.end(), argv.begin(), argv.end());
    return out;
}

int starter(std::span<const std::string> args) {
    if (args.empty()) {
        if (const auto missing = cannot_hold(); !missing.empty()) return std::println("{}", missing), 1;
        return 0;
    }
    const auto refused = [](std::string_view why) { return std::println(std::cerr, "{}", why), kNotStarted; };
    if (args.size() < 3) return refused("nothing to start");
    Within within;
    try {
        within = within_from_json(nlohmann::json::parse(args[0]));
    } catch (const nlohmann::json::exception& e) {
        return refused(std::format("what the program finds: {}", e.what()));
    }
    std::optional<os::channel::endpoint> input;
    if (args[1] == kChannel) {
        auto given = os::channel::endpoint::from_input();
        if (!given) return refused("no channel at this program's input: " + given.error().message());
        input = std::move(*given);
    }
    std::vector<std::pair<std::string, std::string>> env;
    for (auto& [name, value] : luban::platform::environment()) env.emplace_back(name, value);
    // Before the start: a request that comes at once ends what is started then.
    static_cast<void>(os::interrupt::requested());
    auto unit = Unit::start(within, {args.begin() + 2, args.end()}, env, input ? &*input : nullptr);
    // The program's alone from here: it sees its starter go when that lets go of the other end.
    if (input) input->close();
    if (!unit) return refused(unit.error());
    int code = 0;
    {
        const std::jthread asked([&](std::stop_token over) {
            while (!over.stop_requested()) {
                if (os::interrupt::requested()) return unit->terminate();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        const auto ended = unit->wait();
        if (!ended) return refused("the program could not be waited for: " + ended.error().message());
        code = ended->shell_code();
    }
    unit->kill();    // what the program left running goes with it
    return code;
}

Unit::Unit(std::unique_ptr<State> state) : state_(std::move(state)) {}
Unit::Unit(Unit&&) noexcept = default;
Unit& Unit::operator=(Unit&&) noexcept = default;
Unit::~Unit() = default;

std::expected<Unit, std::string> Unit::start(const Within& within, const std::vector<std::string>& argv,
                                             const std::vector<std::pair<std::string, std::string>>& env,
                                             const os::channel::endpoint* input) {
    if (argv.empty()) return std::unexpected("nothing to start");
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
    core::Streams streams{};
    if (input) streams.in = kal_stream{os::channel::detail::stream_of(*input)};
    auto unit = running->start(program, streams);
    if (!unit) return std::unexpected(unit.error().what);
    return Unit(std::make_unique<State>(std::move(*unit)));
}

std::uint64_t Unit::id() const {
    const auto members = state_->held.members();
    return members && !members->programs.empty() ? members->programs.front().id : 0;
}

os::result<os::process::exit_status> Unit::wait() {
    return state_->held.wait().transform([&](const core::Exit& exit) { return ended(exit, state_->asked); }).transform_error(said);
}

os::result<std::optional<os::process::exit_status>> Unit::try_wait() {
    return state_->held.wait(std::chrono::nanoseconds{0})
        .transform([&](const std::optional<core::Exit>& exit) {
            return exit.transform([&](const core::Exit& e) { return ended(e, state_->asked); });
        }).transform_error(said);
}

// The unit's first program may take a request over and go on (session-init lets Ctrl-C go): the unit is ended, as
// a backend's sandbox is when the backend is asked to end.
void Unit::terminate() {
    state_->asked = true;
    kill();
}

void Unit::kill() {
    if (state_) static_cast<void>(state_->held.stop());    // one that was handed on ends nothing
}

}  // namespace luban::subos::held
