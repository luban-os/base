// A program goes on as another one of itself (openbus.handover@0.1): what it saves is there, never do two act, and where the next
// one does not come the first goes on.
import std;
import luban.xbus.handover;
import luban.xbus.router;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
using namespace luban::xbus;
namespace fs = std::filesystem;

namespace {

constexpr bool native_windows = fs::path::preferred_separator == '\\';

struct Bus {
    fs::path          root { fs::temp_directory_path() / std::format("handover-{:x}", std::random_device{}()) };
    Address           at { "local", (root / "router.sock").string() };
    std::atomic<bool> stop { false };
    std::unique_ptr<Router> router;
    std::jthread      runs;

    Bus() {
        fs::create_directories(root);
        router = std::make_unique<Router>(RouterOptions{.root = "host/test", .listen = {at}, .permissions = Permissions::all()});
        if (const auto listens = router->listen(); !listens) throw std::runtime_error(listens.error());
        runs = std::jthread{[this] { router->run(stop); }};
    }
    ~Bus() {
        stop = true;
        runs.join();
        router.reset();
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    std::shared_ptr<Node> node(std::string name) const { return Node::connect({.name = std::move(name), .router = at, .telemetry = false}).value(); }
};

// One that counts, and only while it acts.
struct Counter {
    std::shared_ptr<Node>            node;
    std::atomic<int>                 count { 0 };
    std::atomic<bool>                acts { false };
    std::atomic<std::uint64_t>       term { 0 };
    std::atomic<int>                 resumed { 0 };
    std::chrono::milliseconds        takes { 0 };
    std::string                      not_now;

    Counter(const Bus& bus, std::string name, std::optional<fs::path> from = {}) : node(bus.node(std::move(name))) {
        int is = 0;
        if (from) std::ifstream{*from / "count"} >> is;    // before it says that it is ready
        count = is;
        acts  = !from;
        const auto offered = offer_handover(*node, {.writes = "count 2", .reads = {"count 1", "count 2"},
            .save = [this](const fs::path& into, Moment) -> std::expected<void, std::string> {
                if (!not_now.empty()) return std::unexpected(not_now);
                acts = false;
                std::this_thread::sleep_for(takes);
                std::ofstream{into / "count"} << count;
                return {};
            },
            .resume = [this] { ++resumed, acts = true; }, .begin = [this](std::uint64_t is_) { term = is_, acts = true; }, .waits = from.has_value()});
        if (!offered) throw std::runtime_error(offered.error().message);
    }
};

Moment in(std::chrono::milliseconds most) { return std::chrono::system_clock::now() + most; }

bool eventually(const std::function<bool()>& is) {
    for (int k = 0; k < 500 && !is(); ++k) std::this_thread::sleep_for(10ms);
    return is();
}

}  // namespace

UTest Handover__AnotherGoesOnFromWhatWasSaved{"Handover.AnotherGoesOnFromWhatWasSaved", clause{"XBUS-HANDOVER"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Bus bus;
    auto mover = bus.node("mover");
    auto first = std::make_unique<Counter>(bus, "first");
    first->count = 41;
    auto one = Handover::among(mover, "**");
    expect(fatal(eq(one.size(), 1uz))) << "it is found by what it can do";
    const auto about = one.front().about();
    expect(fatal(about.has_value()));
    expect(eq(about->writes, "count 2") && eq(about->reads.size(), 2uz) && about->state == Handover::State::acts);
    const auto saved = one.front().save(bus.root, in(5s), in(20s));
    expect(fatal(saved.has_value())) << (saved ? "" : saved.error());
    expect(eq(*saved, "count 2") && !first->acts.load() && one.front().about()->state == Handover::State::rests);
    expect(eq(one.front().save(bus.root, in(5s), in(20s)).error(), "it is saved already"));

    Counter second{bus, "second", bus.root};
    auto both = Handover::among(mover, "**");
    expect(fatal(eq(both.size(), 2uz)));
    std::erase_if(both, [&](const Handover& of) { return of.path() == one.front().path(); });
    expect(both.front().about()->state == Handover::State::waits);
    expect(eq(second.count.load(), 41) && !second.acts.load()) << "it has what was saved, and does nothing yet";
    expect(eq(both.front().save(bus.root, in(5s), in(20s)).error(), "it has not begun"));
    first.reset();    // it has ended, and only then the other begins
    expect(both.front().begin(7).has_value());
    expect(second.acts.load() && eq(second.term.load(), 7u));
    expect(!both.front().begin(8).has_value() && eq(second.term.load(), 7u)) << "one begins once";
}};

UTest Handover__WhereNobodyComesItGoesOn{"Handover.WhereNobodyComesItGoesOn", clause{"XBUS-HANDOVER"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Bus bus;
    auto mover = bus.node("mover");
    Counter it{bus, "it"};
    const Handover of = Handover::among(mover, "**").at(0);
    // Whoever moves it calls it off.
    expect(of.save(bus.root, in(5s), in(60s)).has_value() && !it.acts.load());
    expect(of.resume().has_value() && it.acts.load() && eq(it.resumed.load(), 1));
    expect(of.resume().has_value() && eq(it.resumed.load(), 1)) << "one that acts goes on as it is";
    // Whoever moves it is gone.
    expect(of.save(bus.root, in(1s), in(1200ms)).has_value() && !it.acts.load());
    expect(eventually([&] { return it.acts.load(); }) && eq(it.resumed.load(), 2));
    expect(of.about()->state == Handover::State::acts);
    // It cannot now; it takes too long; it is asked for what makes no sense.
    it.not_now = "it is moving";
    expect(eq(of.save(bus.root, in(5s), in(10s)).error(), "it is moving") && it.acts.load());
    it.not_now.clear();
    it.takes = 600ms;
    expect(!of.save(bus.root, in(300ms), in(10s)).has_value());
    expect(eventually([&] { return it.acts.load(); }) && of.about()->state == Handover::State::acts);
    expect(!of.save(bus.root, in(-1s), in(10s)).has_value() && !of.save(bus.root, in(5s), in(1s)).has_value());
    for (const auto* body : {"", "[]", "{\"do\":\"save\"}", "{\"do\":\"save\",\"into\":\"x\",\"by\":5,\"until\":4}", "{\"do\":\"begin\",\"term\":0}", "{\"do\":1}", "{\"do\":\"end\"}"})
        expect(eq(mover->call(of.path(), body).error().code, openbus::ErrorCode::malformed)) << body;
    expect(it.acts.load());
}};
