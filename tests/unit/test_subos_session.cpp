// What runs in a session, as it is told outside, and its end: each command is asked to, and waited for.
import std;
import luban.platform;
import luban.subos.home_view;
import luban.subos.session;
import luban.subos.session.wire;
import luban.testkit;
import nlohmann.json;
import mcpplibs.mtest;
import mcpplibs.os;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace ch = mcpplibs::os::channel;
namespace tk = luban::testkit;
namespace session = luban::subos::session;
namespace wire = luban::subos::session::wire;
using Json = nlohmann::json;

namespace {

child init_child{"session-first-program", [](std::vector<std::string> args) { return session::session_init(args); }};

// A session held by nothing: its supervisor on a thread here, session-init a copy of this program.
struct Session {
    tk::Home                 home = tk::Home::isolated("session");
    luban::subos::HomeView   view{home.dir()};
    std::jthread             runs;
    std::promise<bool>       begun;
    std::promise<int>        over;
    std::future<int>         ended = over.get_future();

    explicit Session(std::vector<std::string> main = {}, std::optional<std::chrono::milliseconds> limit = {}, bool background = false) {
        session::Launch l;
        l.detached = background;
        l.command  = background && !main.empty();
        l.instance = "box";
        if (!main.empty()) main.insert(main.begin(), "--");
        l.argv        = child_command("session-first-program", main);
        l.env         = tk::inherited_env();
        l.exec_env    = {{"PATH", "/usr/bin:/bin"}};
        l.default_cwd = "/";
        l.backend     = "none";
        l.timeout     = limit;
        l.isolation   = {{"backend", "none"}, {"mounts", Json::array({{{"kind", "bind"}, {"src", "/srv"}, {"dst", "/data"}}})}};
        fs::create_directories(view.run_dir("box"));
        runs = std::jthread([this, l = std::move(l)]() mutable {
            over.set_value(session::supervise_here(view, std::move(l), [this](bool well) { begun.set_value(well); }));
        });
    }
    ~Session() { (void)session::stop(view, "box", 0ms); }
    bool started() { return begun.get_future().get(); }

    // A command that joins, as a client has it: asked for over its own channel, which stays open.
    struct Joined {
        std::shared_ptr<ch::endpoint> peer;
        std::shared_ptr<int>          typed;    // the end of its input nobody writes to: a person who is silent
        std::optional<Json> next() const { auto m = wire::receive(*peer); return m ? std::optional(m->json) : std::nullopt; }
    };
    Joined join(std::vector<std::string> argv, bool tty = false) const {
        auto reached = ch::endpoint::connect(view.run_dir("box"), wire::kSessionName);
        const auto pipe = luban::platform::make_pipe();
        Joined joined{.peer = std::make_shared<ch::endpoint>(std::move(*reached)),
                      .typed = {new int((*pipe)[1]), [](int* fd) { luban::platform::close_fd(*fd); delete fd; }}};
        const auto in = luban::platform::stream_of_descriptor((*pipe)[0]);
        const auto out = luban::platform::stream_of_descriptor(luban::platform::open_null());
        const auto err = luban::platform::stream_of_descriptor(luban::platform::open_null());
        const ch::stream* stdio[] = {&in, &out, &err};
        (void)wire::send(*joined.peer, {{"op", "exec"}, {"argv", argv}, {"tty", tty}}, stdio);
        return joined;
    }
};

std::string read(const fs::path& file) { std::ifstream in(file); return {std::istreambuf_iterator<char>(in), {}}; }
bool comes(const fs::path& file) { for (int i = 0; i != 200 && !fs::exists(file); ++i) std::this_thread::sleep_for(20ms); return fs::exists(file); }

}  // namespace

UTest Session__SaysWhatRunsInIt{"Session.SaysWhatRunsInIt", tag{"area:subos"}, clause{"SES-WHO"}, clause{"SES-ISOLATION-KEPT"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    Session s{{"/bin/sh", "-c", "exec /bin/sleep 60"}};
    expect(fatal(s.started()));
    const auto mark = s.home.root() / "mark";
    const auto before = std::chrono::system_clock::now() - 1s;
    // Longer together than one message may be, each of them no more than an exec request is.
    const std::string large(60'000, 'x');
    auto one = s.join({"/bin/sh", "-c", std::format("echo $XLINGS_SESSION_COMMAND > {0}.new; mv {0}.new {0}; exec sleep 60", mark.string()), large});
    expect(fatal(one.next().has_value()));
    std::vector<Session::Joined> more;
    for (int i = 0; i != 4; ++i) { more.push_back(s.join({"/bin/sh", "-c", "exec sleep 60", large})); (void)more.back().next(); }
    const auto shell = s.join({"/bin/sh", "-i"}, true);
    expect(fatal(shell.next().has_value()));

    auto told = session::who(s.view, "box");
    expect(fatal(told.has_value()));
    expect(fatal(eq(told->size(), std::size_t{7})));
    expect(eq(told->at(0).number, 0) && eq(told->at(0).argv.back(), "exec /bin/sleep 60") && !told->at(0).tty);
    expect(eq(told->at(1).argv.size(), std::size_t{4}) && eq(told->at(1).argv.back().size(), large.size()) && !told->at(1).tty);
    expect(told->at(6).tty && eq(told->at(6).argv, std::vector<std::string>{"/bin/sh", "-i"}));
    for (const auto& c : *told) expect(c.since > before && c.since < std::chrono::system_clock::now() + 1s) << c.number;
    expect(std::ranges::none_of(*told, &session::Command::here)) << "this process runs in none of them";

    // Each has its own mark, by which a process inside finds the command it belongs to.
    expect(fatal(comes(mark)));
    auto mine = read(mark);
    mine.erase(mine.find_last_not_of('\n') + 1);
    tk::set_env(std::string(session::kCommandEnv), mine);
    told = session::who(s.view, "box");
    tk::unset_env(std::string(session::kCommandEnv));
    expect(fatal(told.has_value()));
    for (const auto& c : *told) expect(eq(c.here, c.number == 1)) << c.number;

    const auto info = session::find(s.view, "box");
    expect(fatal(info.has_value()));
    expect(eq(info->isolation.at("mounts").at(0).value("src", ""), "/srv"));
    expect(!session::who(s.view, "another").has_value()) << "no session, nothing to tell";
}};

UTest Session__EndsWhenWhatRunsInItHasEnded{"Session.EndsWhenWhatRunsInItHasEnded", tag{"area:subos"}, clause{"SES-STOP-ASKS"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    Session s;
    expect(fatal(s.started()));
    const auto at = s.home.root();
    // One that puts its things in order before it goes, and one that a shell at a terminal started: the shell lets a
    // request to end pass, and is told that the terminal goes.
    const auto tidy = s.join({"/bin/sh", "-c", std::format("trap 'sleep 0.3; echo saved > {0}/saved; exit 0' TERM; echo > {0}/ready; while :; do sleep 0.05; done", at.string())});
    const auto shell = s.join({"/bin/sh", "-i", "-c", std::format("trap 'echo told > {0}/told; exit 0' HUP; trap '' TERM; echo > {0}/there; while :; do sleep 0.05; done", at.string())}, true);
    expect(fatal(comes(at / "ready") && comes(at / "there")));
    const auto asked = std::chrono::steady_clock::now();
    expect(session::stop(s.view, "box", 20s));
    const auto took = std::chrono::steady_clock::now() - asked;
    expect(took > 250ms && took < 10s) << std::chrono::duration_cast<std::chrono::milliseconds>(took).count();
    expect(eq(read(at / "saved"), "saved\n") && eq(read(at / "told"), "told\n"));
    // Who waits for them hears how they ended, and the session ended well.
    (void)tidy.next();
    const auto end = tidy.next();
    expect(end && eq(end->value("exit", -1), 0));
    expect(eq(s.ended.get(), 0));
}};

UTest Session__InTheBackgroundForACommandIsThereAsLongAsThatRuns{"Session.InTheBackgroundForACommandIsThereAsLongAsThatRuns", tag{"area:subos"}, clause{"SES-COMMAND"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    const auto go = fs::temp_directory_path() / std::format("session-go-{}", luban::platform::get_pid());
    // Its input has nothing in it: a program that reads to the end comes to it.
    Session s{{"/bin/sh", "-c", std::format("cat; until [ -e {} ]; do sleep 0.02; done; exit 3", go.string())}, {}, true};
    expect(fatal(s.started()));
    const auto told = session::who(s.view, "box");
    expect(fatal(told.has_value() && told->size() == 1));
    expect(eq(told->front().number, 0) && session::find(s.view, "box").has_value());
    std::ofstream{go};
    expect(fatal(s.ended.wait_for(20s) == std::future_status::ready));
    expect(eq(s.ended.get(), 3) && !session::find(s.view, "box"));
    fs::remove(go);
    // One that cannot be started is no session.
    Session none{{"/nowhere/program"}, {}, true};
    expect(!none.started());
    expect(eq(none.ended.get(), session::kExitNotFound) && !session::find(none.view, "box"));
}};

UTest Session__OneThatDoesNotEndIsEndedAfterTheGrace{"Session.OneThatDoesNotEndIsEndedAfterTheGrace", tag{"area:subos"}, clause{"SES-STOP-ASKS"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    Session s;
    expect(fatal(s.started()));
    const auto at = s.home.root();
    const auto deaf = s.join({"/bin/sh", "-c", std::format("trap '' TERM HUP; echo > {0}/ready; while :; do sleep 0.05; done", at.string())});
    expect(fatal(deaf.next().has_value() && comes(at / "ready")));
    const auto asked = std::chrono::steady_clock::now();
    auto stopping = std::async(std::launch::async, [&] { return session::stop(s.view, "box", 1500ms); });
    std::this_thread::sleep_for(500ms);
    // Meanwhile it is told of, and nobody comes to it any more.
    const auto told = session::who(s.view, "box");
    expect(told && eq(told->size(), std::size_t{1}));
    const auto late = s.join({"/bin/sh", "-c", std::format("echo > {0}/late", at.string())}).next();
    expect(late && late->contains("error") && eq(late->value("code", 0), session::kExitSetup));
    expect(stopping.get());
    const auto took = std::chrono::steady_clock::now() - asked;
    expect(took >= 1400ms && took < 8s) << std::chrono::duration_cast<std::chrono::milliseconds>(took).count();
    expect(!fs::exists(at / "late") && !session::find(s.view, "box"));
}};

// A command is in a session of its own, which no group of its starter's reaches: the first program ends it.
UTest Session__AtItsLimitLeavesNothing{"Session.AtItsLimitLeavesNothing", tag{"area:subos"}, clause{"SES-LEFTOVERS"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    const auto mark = tk::Home::isolated("marks");
    const auto pids = mark.dir() / "pids";
    {
        // One that lets a request to end pass, and one that left for a session of its own.
        Session s{{"/bin/sh", "-c", std::format("trap '' TERM; setsid /bin/sleep 60 & echo $! > '{0}.b'; echo $$ > '{0}.a'; mv '{0}.a' '{0}'; while :; do sleep 1; done", pids.string())},
                  500ms};
        expect(fatal(s.started()));
        expect(fatal(comes(pids)));
        expect(fatal(s.ended.wait_for(20s) == std::future_status::ready));
        expect(eq(s.ended.get(), session::kExitTimeout));
    }
    for (const auto& file : {pids, fs::path(pids.string() + ".b")}) {
        int pid = 0;
        std::istringstream(read(file)) >> pid;
        expect(fatal(pid > 0));
        expect(!fs::exists(std::format("/proc/{}", pid))) << file.string();
    }
}};

UTest Session__TakesWhatACommandLeft{"Session.TakesWhatACommandLeft", tag{"area:subos"}, clause{"SES-LEFTOVERS"}, only{mcpplibs::mtest::platform::linux}, [] {
    if constexpr (!tk::is_linux) return skip("session-init is implemented on Linux");
    const auto mark = tk::Home::isolated("marks");
    const auto file = mark.dir() / "pid";
    Session s{{"/bin/sh", "-c", std::format("setsid /bin/sleep 60 >/dev/null 2>&1 & echo $! > '{0}'; exit 3", file.string())}};
    expect(fatal(s.started()));
    expect(fatal(s.ended.wait_for(20s) == std::future_status::ready));
    expect(eq(s.ended.get(), 3));
    int pid = 0;
    std::istringstream(read(file)) >> pid;
    expect(fatal(pid > 0));
    expect(!fs::exists(std::format("/proc/{}", pid)));
}};
