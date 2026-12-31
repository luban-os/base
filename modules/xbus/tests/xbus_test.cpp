// XBus, openbus's implementation (design 2026-10-22):
// its router passes openbus's conformance; its nodes offer, call,
// subscribe, publish and get answers through the public interface only;
// two routers linked over a pipe see each other's endpoints; a node finds
// its router again after a restart; the router says what it carries;
// every node and the router answer their process's telemetry.
import std;
import nlohmann.json;
import openbus;
import openbus.conformance;
import luban.xbus.router;
import luban.xbus.node;
import luban.xbus.raw;
import luban.xbus.detail.backend;
import luban.xbus.detail.conn;
import luban.telemetry;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;
using openbus::Permissions;

namespace {

// Of this system's own programs; an image's local channel is openkal's on Windows too.
constexpr bool native_windows = fs::path::preferred_separator == '\\';

// A directory of the test's own, its name short enough for a local socket everywhere.
struct Home {
    fs::path root;
    explicit Home(std::string_view name) {
        static std::atomic<int> made { 0 };
        root = fs::temp_directory_path() / std::format("{}-{:x}-{}", name, std::random_device{}(), ++made);
        fs::create_directories(root);
    }
    ~Home() { std::error_code ec; fs::remove_all(root, ec); }
};

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Why it did not; nothing where it did.
std::string why(const auto& result) {
    if (result) return {};
    if constexpr (requires { result.error().message; }) return result.error().message;
    else if constexpr (requires { openbus::name_of(result.error()); }) return std::string(openbus::name_of(result.error()));
    else return std::string(result.error());
}

// A router on a thread of its own, at a local address in the test's home.
struct Running {
    std::unique_ptr<luban::xbus::Router> router;
    std::atomic<bool> stop { false };
    std::jthread thread;
    luban::xbus::Address at;
    explicit Running(const fs::path& dir, std::string root = "host/test", std::size_t held = 4096, std::size_t placed = 256) {
        at = luban::xbus::Address{"local", (dir / "router.sock").string()};
        router = std::make_unique<luban::xbus::Router>(luban::xbus::RouterOptions{.root = std::move(root), .listen = {at}, .permissions = Permissions::all(), .log = dir / "router.ndjson",
                                                                                         .held_limit = held, .placed_limit = placed});
        if (auto l = router->listen(); !l) throw std::runtime_error(l.error());
        thread = std::jthread([this] { router->run(stop); });
    }
    ~Running() {
        stop = true;
        if (thread.joinable()) thread.join();
    }
};

// Whether the router's nodes reach it over a channel that carries memory (bus/topology says it of each).
bool memory_travels(luban::xbus::Node& any) {
    const auto told = any.call("bus/topology");
    if (!told) return false;
    const auto nodes = Json::parse(*told | std::views::join | std::ranges::to<std::string>())["nodes"];
    return std::ranges::all_of(nodes, [](const Json& n) { return n.value("handles", false); });
}

struct Raw final : openbus::conformance::Connection {
    std::unique_ptr<luban::xbus::RawConnection> c;
    bool send(std::string_view b) override { return c->send(b); }
    std::optional<std::string> receive(std::chrono::milliseconds w) override { return c->receive(w); }
};

std::shared_ptr<luban::xbus::Node> node(const luban::xbus::Address& at, std::string name) {
    auto n = luban::xbus::Node::connect({.name = std::move(name), .router = at});
    if (!n) throw std::runtime_error(n.error());
    return *n;
}

}  // namespace

UTest Xbus__TheRouterPassesOpenbusConformance{"Xbus.TheRouterPassesOpenbusConformance", tag{"luban"}, tag{"area:luban"}, clause{"OPENBUS-CONFORMANCE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-conformance"};
    Running r(home.root);
    const auto report = openbus::conformance::check([&]() -> std::unique_ptr<openbus::conformance::Connection> {
        auto c = luban::xbus::RawConnection::connect(r.at);
        if (!c) return nullptr;
        auto raw = std::make_unique<Raw>();
        raw->c = std::move(*c);
        return raw;
    });
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(report.held, 25));
}};

UTest Xbus__NodesOfferCallSubscribeAndPublish{"Xbus.NodesOfferCallSubscribeAndPublish", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-node"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    expect(eq(client->root(), "host/test"));

    // A service: three replies, streamed; who called, said.
    std::string caller_actor;
    expect(fatal(static_cast<bool>(server->offer("service/demo/count", {.verb = "count", .effect = "read"}, [&](luban::xbus::Call c) {
        caller_actor = c.actor();
        for (int k = 1; k <= 3; ++k) c.reply(std::to_string(k));
        c.end();
    }))));
    const auto parts = client->call("service/demo/count");
    expect(fatal(static_cast<bool>(parts.has_value()))) << why(parts);
    expect(eq(*parts, (std::vector<std::string>{"1", "2", "3"})));
    expect(eq(caller_actor, "program:client"));
    std::vector<std::string> each;
    expect(fatal(static_cast<bool>(client->call_each("service/demo/count", {}, [&](std::string_view p) { each.emplace_back(p); }))));
    expect(eq(each.size(), 3u));
    const auto missing = client->call("service/demo/nothing", {}, 2s);
    expect(fatal(!static_cast<bool>(missing.has_value())));
    expect(eq(missing.error().code, openbus::ErrorCode::not_found));
    // One node per path.
    const auto twice = client->offer("service/demo/count");
    expect(fatal(!static_cast<bool>(twice.has_value())));
    expect(eq(twice.error().code, openbus::ErrorCode::taken));

    // Resolve: this one, absolute.
    const auto found = client->resolve("**/demo/*");
    expect(fatal(static_cast<bool>(found.has_value())));
    expect(fatal(eq(found->size(), 1u)));
    expect(eq(found->front().path, "host/test/service/demo/count"));
    expect(eq(found->front().name, "server"));

    // Publish/subscribe; a retained topic's last word to a late subscriber; events.
    expect(fatal(static_cast<bool>(server->offer("topic/demo/news", {.kind = openbus::EndpointKind::topic, .retained = true}))));
    std::mutex m;
    std::condition_variable cv;
    std::vector<luban::xbus::Message> got;
    const auto sub = client->subscribe("topic/demo/*", [&](const luban::xbus::Message& msg) {
        std::lock_guard l(m);
        got.push_back(msg);
        cv.notify_all();
    });
    std::this_thread::sleep_for(100ms);
    expect(fatal(static_cast<bool>(server->publish("topic/demo/news", "first"))));
    expect(fatal(static_cast<bool>(server->event("topic/demo/tick", 42))));
    {
        std::unique_lock l(m);
        expect(fatal(static_cast<bool>(cv.wait_for(l, 3s, [&] { return got.size() >= 2; })))) << got.size();
    }
    expect(eq(got[0].body, "first"));
    expect(eq(got[0].path, "host/test/topic/demo/news"));
    expect(static_cast<bool>(got[1].event));
    expect(eq(got[1].value, 42u));
    client->unsubscribe(sub);
    std::promise<std::string> late;
    auto later = node(r.at, "late");
    later->subscribe("topic/demo/news", [&](const luban::xbus::Message& msg) { late.set_value(msg.body); });
    auto f = late.get_future();
    expect(fatal(eq(f.wait_for(3s), std::future_status::ready)));
    expect(eq(f.get(), "first"));

    // A broadcast; a ping's round trip.
    std::promise<std::string> heard;
    server->on_broadcast([&](const luban::xbus::Message& msg) { heard.set_value(msg.body); });
    expect(fatal(static_cast<bool>(client->broadcast("hello all"))));
    auto h = heard.get_future();
    expect(fatal(eq(h.wait_for(3s), std::future_status::ready)));
    expect(eq(h.get(), "hello all"));
    const auto rtt = client->ping();
    expect(fatal(static_cast<bool>(rtt.has_value())));
    expect(lt(*rtt, 50ms));

    // A node that leaves: its endpoints with it.
    server->close();
    std::this_thread::sleep_for(200ms);
    const auto after = client->call("service/demo/count", {}, 2s);
    expect(fatal(!static_cast<bool>(after.has_value())));
    expect(eq(after.error().code, openbus::ErrorCode::not_found));
}};

// One that answers for a thousand names offers one.
// A name is said under a channel of its own: where two offers at once had one between them, one of them was never answered, and its name
// was given up five seconds later.
UTest Xbus__NamesAreOfferedFromManyThreadsAtOnce{"Xbus.NamesAreOfferedFromManyThreadsAtOnce", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    constexpr int kThreads = 16, kNames = 200;
    Home home{"xb"};
    Running r{home.root};
    auto node = luban::xbus::Node::connect({.name = "many", .router = r.at});
    expect(fatal(node.has_value()));
    std::atomic<int> refused { 0 };
    const auto from = std::chrono::steady_clock::now();
    {
        std::barrier begin { kThreads };
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t)
            threads.emplace_back([&, t] {
                begin.arrive_and_wait();
                for (int n = 0; n < kNames; ++n) {
                    const auto name = std::format("many/{}/{}", t, n);
                    if (!(*node)->offer(name, {}, [](luban::xbus::Call c) { c.reply(c.path()); })) ++refused;
                    (*node)->withdraw(name);
                }
            });
    }
    expect(eq(refused.load(), 0));
    expect(std::chrono::steady_clock::now() - from < 5s) << "none waited for an answer that went to another";
    (*node)->close();
}};

UTest Xbus__ATreeIsOfferedOnce{"Xbus.ATreeIsOfferedOnce", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-tree"};
    Running    r(home.root);
    auto       offers = node(r.at, "offers"), asks = node(r.at, "asks");
    const auto until = [](const auto& so) {
        for (int i = 0; i < 500 && !so(); ++i) std::this_thread::sleep_for(10ms);
        return so();
    };
    const auto echo = [](std::string_view as) { return [as](luban::xbus::Call c) { c.reply(std::format("{} {}", as, c.path().substr(c.path().rfind('/') + 1))), c.end(); }; };
    expect(offers->offer("run/5/outside/**", {}, echo("tree")).has_value() && offers->offer("run/5/outside/near", {}, echo("near")).has_value());
    const auto says = [&](std::string path) { return asks->call(std::move(path), "", 5s).transform([](const auto& all) { return all.front(); }).value_or("nothing"); };
    expect(eq(says("run/5/outside/start"), "tree start") && eq(says("run/5/outside/near"), "near near") && eq(says("run/5/other"), "nothing") && eq(says("run/6/outside/start"), "nothing"));
    expect(!asks->offer("run/5/outside/start", {}, echo("another")).has_value()) << "what is in a tree is its node's alone";
    const auto found = asks->resolve("run/*/**");
    expect(found && eq(found->size(), 2u));
    offers->withdraw("run/5/outside/near");
    expect(until([&] { return says("run/5/outside/near") == "tree near"; }));
    offers->withdraw("run/5/outside/**");
    expect(until([&] { return says("run/5/outside/start") == "nothing"; }) && asks->offer("run/5/outside/start", {}, echo("another")).has_value());
}};

UTest Xbus__ANodeFindsItsRouterAgainAndSaysEverythingAgain{"Xbus.ANodeFindsItsRouterAgainAndSaysEverythingAgain", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-reconnect"};
    auto r = std::make_unique<Running>(home.root);
    auto server = node(r->at, "server");
    expect(fatal(static_cast<bool>(server->offer("service/demo/up", {}, [](luban::xbus::Call c) { c.reply("yes"); c.end(); }))));
    std::atomic<int> welcomes { 0 };
    const auto told = luban::xbus::Node::connect({.name = "told", .router = r->at, .welcomed = [&] { ++welcomes; }});
    expect(fatal(static_cast<bool>(told.has_value()))) << why(told);
    r.reset();                                   // the router goes away
    std::this_thread::sleep_for(300ms);
    r = std::make_unique<Running>(home.root);  // and comes back at the same address
    auto client = node(r->at, "client");
    std::expected<std::vector<std::string>, luban::xbus::CallError> answer = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 50 && !answer; ++k) {
        answer = client->call("service/demo/up", {}, 1s);
        if (!answer) std::this_thread::sleep_for(100ms);
    }
    expect(fatal(static_cast<bool>(answer.has_value()))) << "the server offered again by itself";
    expect(eq(answer->front(), "yes"));
    for (int k = 0; k < 50 && welcomes < 2; ++k) std::this_thread::sleep_for(100ms);
    expect(eq(welcomes.load(), 2)) << "a node is told of each router that answers it";
}};

// Whoever only looks whether a router is there connects and leaves. Many at once keep nobody waiting.
UTest Xbus__WhoComesAndGoesHoldsUpNobody{"Xbus.WhoComesAndGoesHoldsUpNobody", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-gone"};
    const luban::xbus::Address at{"local", (home.root / "router.sock").string()};
    luban::xbus::Router router({.root = "host/test", .listen = {at}, .permissions = Permissions::all(), .log = {}});
    expect(fatal(static_cast<bool>(router.listen())));
    // Nobody takes them yet: as many come and go as the system lets wait. Where that is one at a time, a loader older than openkal
    // 0.27.6 has the next wait for ever.
    std::promise<int> came;
    auto              all = came.get_future();
    std::thread([at, came = std::move(came)]() mutable {
        int n = 0;
        while (n < 60 && luban::xbus::RawConnection::connect(at)) ++n;
        came.set_value(n);
    }).detach();    // it ends with the listener
    if (all.wait_for(20s) != std::future_status::ready) skip("this loader is older than openkal 0.27.6");
    expect(ge(all.get(), 1));
    std::atomic<bool> stop { false };
    const std::jthread runs{[&] { router.run(stop); }};
    const auto from = std::chrono::steady_clock::now();
    const auto met = luban::xbus::Node::connect({.name = "client", .router = at, .telemetry = false});
    const auto took = std::chrono::steady_clock::now() - from;
    stop = true;
    expect(static_cast<bool>(met) && took < 1s) << why(met) << " after " << std::chrono::duration_cast<std::chrono::milliseconds>(took).count() << " ms";
}};

// A router may see the end of a node's connection after the node's next one: what was offered over the first is not lost.
UTest Xbus__WhatIsTakenIsOfferedUntilItIsFree{"Xbus.WhatIsTakenIsOfferedUntilItIsFree", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-taken"};
    const luban::xbus::Address at{"local", (home.root / "router.sock").string()};
    const auto offers = [](luban::xbus::RawConnection& c, std::string_view path) {
        const auto frame = [](openbus::Kind kind, const openbus::Fields& fields) {
            return openbus::encode({.kind = static_cast<std::uint8_t>(kind), .codec = static_cast<std::uint16_t>(openbus::Codec::fields), .payload = fields.encode()});
        };
        return c.send(frame(openbus::Kind::hello, {{"node", "one"}, {"name", "one"}}) + frame(openbus::Kind::offer, {{"path", std::string(path)}, {"kind", "service"}}));
    };
    {
        // The end of the first and all of the second are read in one round.
        luban::xbus::Router router({.root = "host/test", .listen = {at}, .permissions = Permissions::all(), .log = {}});
        expect(fatal(static_cast<bool>(router.listen())));
        const auto rounds = [&] { for (int k = 0; k < 20; ++k) router.run_once(5); };
        auto first = luban::xbus::RawConnection::connect(at);
        expect(fatal(first && offers(**first, "service/a")));
        rounds();
        auto second = luban::xbus::RawConnection::connect(at);
        expect(fatal(static_cast<bool>(second)));
        rounds();
        first->reset();
        expect(offers(**second, "service/a"));
        rounds();
        expect(router.topology_json().contains("host/test/service/a")) << router.topology_json();
    }
    Running r(home.root);
    auto held = luban::xbus::RawConnection::connect(r.at);
    expect(fatal(held && offers(**held, "service/a")));
    auto client = node(r.at, "client");
    const auto answers = [&](std::string_view path) {
        for (int k = 0; k < 100; ++k, std::this_thread::sleep_for(50ms))
            if (client->call(std::string(path), {}, 1s)) return true;
        return false;
    };
    // Offered before the router is there: the router is told of it when it answers.
    const luban::xbus::Address later{"local", (home.root / "later.sock").string()};
    auto server = luban::xbus::Node::connect({.name = "server", .router = later, .connect_wait = 200ms, .patient = true});
    expect(fatal(static_cast<bool>(server)));
    const auto yes = [](luban::xbus::Call c) { c.reply("yes"); c.end(); };
    for (const auto* path : {"service/a", "service/b"}) expect(static_cast<bool>((*server)->offer(path, {}, yes)));
    expect(fatal(static_cast<bool>(r.router->listen(later, {}, Permissions::all()))));
    expect(answers("service/b"));
    expect(!static_cast<bool>(client->call("service/a", {}, 300ms))) << "it is the other's";
    held->reset();
    expect(answers("service/a"));
}};

// A channel is one connection's: what is answered late is not the answer to another's question.
UTest Xbus__ACallOfARouterThatIsGoneIsAnsweredToNobody{"Xbus.ACallOfARouterThatIsGoneIsAnsweredToNobody", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-late"};
    auto r = std::make_unique<Running>(home.root);
    auto server = node(r->at, "server");
    std::mutex m;
    std::vector<luban::xbus::Call> kept;
    expect(fatal(static_cast<bool>(server->offer("service/late", {}, [&](luban::xbus::Call c) {
        const std::lock_guard l(m);
        kept.push_back(std::move(c));
    }))));
    const auto waits_for = [&](std::size_t n) {
        for (int k = 0; k < 300; ++k, std::this_thread::sleep_for(20ms))
            if (const std::lock_guard l(m); kept.size() >= n) return true;
        return false;
    };
    const auto asks = [&](std::string_view name) {
        return std::async(std::launch::async, [&, name = std::string(name)] {
            auto one = node(r->at, name);
            return one->call("service/late", name, 10s);
        });
    };
    auto first = asks("first");
    expect(fatal(waits_for(1)));
    r.reset();
    const auto gone = first.get();
    expect(fatal(!static_cast<bool>(gone)));
    expect(eq(gone.error().code, openbus::ErrorCode::gone));
    r = std::make_unique<Running>(home.root);
    for (int k = 0; k < 300 && !server->connected(); ++k) std::this_thread::sleep_for(20ms);
    auto second = asks("second");
    for (int k = 0; k < 10 && second.wait_for(500ms) == std::future_status::ready; ++k) second = asks("second");   // not offered again yet
    expect(fatal(waits_for(2)));
    const std::lock_guard l(m);
    expect(kept[0].cancelled()) << "nobody waits for it";
    expect(!kept[0].reply("first's"));
    expect(!kept[0].end());
    expect(kept.back().reply("second's"));
    expect(kept.back().end());
    const auto said = second.get();
    expect(fatal(static_cast<bool>(said))) << why(said);
    expect(eq(said->size(), 1u));
    expect(eq(said->front(), "second's"));
}};

UTest Xbus__ANodeThatIsClosedHasNoQuestionLeft{"Xbus.ANodeThatIsClosedHasNoQuestionLeft", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-closed"};
    Running r(home.root);
    auto server = node(r.at, "server"), client = node(r.at, "client");
    std::atomic<bool> asked { false };
    expect(fatal(static_cast<bool>(server->offer("service/silent", {}, [&](luban::xbus::Call) { asked = true; }))));
    auto waiting = std::async(std::launch::async, [&] { return client->call("service/silent", {}, 60s); });
    for (int k = 0; k < 300 && !asked; ++k) std::this_thread::sleep_for(20ms);
    client->close();
    expect(fatal(waiting.wait_for(10s) == std::future_status::ready));
    expect(eq(waiting.get().error().code, openbus::ErrorCode::gone));
    expect(!client->connected());
    expect(eq(client->call("service/silent", {}, 60s).error().code, openbus::ErrorCode::gone));
}};

UTest Xbus__APatientNodeWaitsForItsRouter{"Xbus.APatientNodeWaitsForItsRouter", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NODE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-patient"};
    const luban::xbus::Address at{"local", (home.root / "router.sock").string()};
    // A program that starts before the bus: no router answers yet.
    expect(!static_cast<bool>(luban::xbus::Node::connect({.name = "eager", .router = at, .connect_wait = 200ms}).has_value()));
    auto waiting = luban::xbus::Node::connect({.name = "desk", .router = at, .connect_wait = 200ms, .patient = true});
    expect(fatal(static_cast<bool>(waiting.has_value()))) << why(waiting);
    auto desk = *waiting;
    expect(!static_cast<bool>(desk->connected()));
    expect(fatal(static_cast<bool>(desk->offer("service/xdesk/state", {}, [](luban::xbus::Call c) { c.reply("{}"); c.end(); }))));
    std::atomic<int> heard{0};
    desk->subscribe("topic/luban/systems", [&](const luban::xbus::Message&) { ++heard; });
    Running r(home.root);   // the bus comes
    auto client = node(r.at, "client");
    std::expected<std::vector<std::string>, luban::xbus::CallError> answer = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 60 && !answer; ++k) {
        answer = client->call("service/xdesk/state", {}, 1s);
        if (!answer) std::this_thread::sleep_for(100ms);
    }
    expect(fatal(static_cast<bool>(answer.has_value()))) << "what it offered while waiting, offered when the router came";
    expect(eq(answer->front(), "{}"));
    expect(static_cast<bool>(desk->connected()));
    for (int k = 0; k < 30 && heard == 0; ++k) {
        client->publish("topic/luban/systems", "up");
        std::this_thread::sleep_for(100ms);
    }
    expect(gt(heard.load(), 0)) << "and its subscription made then";
}};

UTest Xbus__TwoRoutersLinkedOverAPipeSeeEachOther{"Xbus.TwoRoutersLinkedOverAPipeSeeEachOther", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-LINK"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-link"};
    fs::create_directories(home.root / "host");
    fs::create_directories(home.root / "guest");
    // The pipe: what one router sends, the other is fed -- as a carrier's
    // channel would. It outlives the routers (their threads send to it until
    // they stop).
    std::shared_ptr<luban::xbus::PipeEnd> to_host, to_guest;
    std::mutex wire;
    Running host(home.root / "host", "host/test");
    Running guest(home.root / "guest", "host/test/system/m");
    to_guest = guest.router->adopt({.send = [&](std::string_view b) {
        std::lock_guard l(wire);
        if (to_host) to_host->feed(b);
        return true;
    }}, Permissions::all());
    {
        std::lock_guard l(wire);
        to_host = host.router->link({.send = [&](std::string_view b) { to_guest->feed(b); return true; }}, Permissions::under("host/test/system/m"));
    }
    auto inside = node(guest.at, "inside");
    expect(fatal(static_cast<bool>(inside->offer("service/xdesk/state", {.verb = "state", .effect = "read"}, [](luban::xbus::Call c) { c.reply("{\"windows\":3}"); c.end(); }))));
    expect(fatal(static_cast<bool>(inside->offer("topic/xdesk/events", {.kind = openbus::EndpointKind::topic}))));
    auto outside = node(host.at, "outside");
    std::vector<luban::xbus::Resolved> seen;
    for (int k = 0; k < 50 && seen.size() < 2; ++k) {
        seen = outside->resolve("host/test/system/m/**").value_or(std::vector<luban::xbus::Resolved>{});
        // Apart from what every router and node offers of itself (bus/, node/<id>/telemetry).
        std::erase_if(seen, [](const luban::xbus::Resolved& e) {
            return e.path.find("/bus/") != std::string::npos || e.path.find("/node/") != std::string::npos;
        });
        if (seen.size() < 2) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(eq(seen.size(), 2u))) << "the guest's endpoints, offered over the link";
    expect(!static_cast<bool>(seen.front().via.empty())) << "and said where they came through";
    const auto state = outside->call("host/test/system/m/service/xdesk/state");
    expect(fatal(static_cast<bool>(state.has_value()))) << why(state);
    expect(eq(state->front(), "{\"windows\":3}"));
    // A subscription on the host, a publication in the system.
    std::promise<std::string> event;
    std::once_flag once;
    outside->subscribe("host/test/system/*/topic/xdesk/events", [&](const luban::xbus::Message& msg) {
        std::call_once(once, [&] { event.set_value(msg.body); });
    });
    std::this_thread::sleep_for(200ms);
    expect(fatal(static_cast<bool>(inside->publish("topic/xdesk/events", "focus"))));
    auto e = event.get_future();
    expect(fatal(eq(e.wait_for(3s), std::future_status::ready))) << "a publication crossed the link";
    expect(eq(e.get(), "focus"));
    expect(eq(host.router->links(), 1u));
    // The link goes: what came through it is withdrawn.
    to_host->closed();
    std::this_thread::sleep_for(300ms);
    const auto gone = outside->call("host/test/system/m/service/xdesk/state", {}, 2s);
    expect(!static_cast<bool>(gone.has_value()));
}};

UTest Xbus__TheRouterSaysWhatItCarries{"Xbus.TheRouterSaysWhatItCarries", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-OBSERVE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-observe"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    expect(fatal(static_cast<bool>(server->offer("service/demo/echo", {.verb = "echo", .effect = "read"}, [](luban::xbus::Call c) { c.reply(c.body()); c.end(); }))));
    // The trace: every frame routed, while somebody listens.
    std::atomic<int> traced{0};
    auto monitor = node(r.at, "monitor");
    monitor->subscribe("bus/trace", [&](const luban::xbus::Message&) { ++traced; });
    std::this_thread::sleep_for(100ms);
    for (int k = 0; k < 20; ++k) expect(fatal(static_cast<bool>(client->call("service/demo/echo", "x"))));
    std::this_thread::sleep_for(200ms);
    expect(ge(traced.load(), 40)) << "a call and its reply-end each traced";

    const auto stats = client->call("bus/stats");
    expect(fatal(static_cast<bool>(stats.has_value())));
    const auto s = Json::parse(stats->front());
    bool counted = false;
    for (const auto& e : s["endpoints"])
        if (e["path"] == "host/test/service/demo/echo") {
            counted = true;
            expect(eq(e["calls"], 20));
            expect(eq(e["latency_ns"]["count"], 20));
            expect(gt(e["latency_ns"]["p50"].get<std::uint64_t>(), 0u));
        }
    expect(static_cast<bool>(counted)) << s.dump(1);
    const auto topo = Json::parse(client->call("bus/topology")->front());
    expect(eq(topo["root"], "host/test"));
    expect(ge(topo["nodes"].size(), 3u));
    expect(eq(topo["nodes"][0]["transport"], "local"));
    const auto verbs = Json::parse(client->call("bus/verbs")->front());
    expect(static_cast<bool>(std::ranges::any_of(verbs, [](const Json& v) { return v["verb"] == "echo" && v["effect"] == "read"; }))) << verbs.dump();
    // Its log: who came and went.
    const auto log = read_file(home.root / "router.ndjson");
    expect(ne(log.find("\"event\":\"connect\""), std::string::npos)) << log;
    expect(ne(log.find("\"event\":\"offer\""), std::string::npos)) << log;
}};

// What a node says of itself is its own to say, and need not be text: the router goes on, and tells of the others.
UTest Xbus__WhatIsNoTextHarmsNobody{"Xbus.WhatIsNoTextHarmsNobody", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-OBSERVE"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-no-text"};
    Running r(home.root);
    auto odd = node(r.at, "odd\xff\xfe");
    expect(fatal(static_cast<bool>(odd->offer("service/odd", {.verb = "ec\xffho", .effect = "read"}, [](luban::xbus::Call c) { c.end(); }))));
    auto client = node(r.at, "client");
    for (const auto* what : {"bus/stats", "bus/topology", "bus/verbs", "bus/links", "bus/telemetry"}) {
        const auto told = client->call(what);
        expect(fatal(told.has_value())) << what << ": " << why(told);
        expect(!Json::parse(*told | std::views::join | std::ranges::to<std::string>(), nullptr, false).is_discarded()) << what;
    }
    expect(read_file(home.root / "router.ndjson").contains("\"client\""));
}};

UTest Xbus__ObjectsAreFoundByWhatTheyDoAndACompositeIsOneOfThem{"Xbus.ObjectsAreFoundByWhatTheyDoAndACompositeIsOneOfThem", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-OBJECTS"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-objects"};
    Running r(home.root);
    // Two memory devices on two nodes, and a node that makes one of them.
    auto a = node(r.at, "device-a");
    auto b = node(r.at, "device-b");
    auto fuser = node(r.at, "fuser");
    const luban::xbus::OfferOptions memory{.kind = openbus::EndpointKind::device, .interfaces = {"openhal.memory@0.3"}};
    auto with = [](luban::xbus::OfferOptions o, std::string size) { o.properties = {{"capacity", std::move(size)}}; return o; };
    expect(fatal(static_cast<bool>(a->offer("device/memory/0", with(memory, "16g")))));
    expect(fatal(static_cast<bool>(b->offer("device/memory/1", with(memory, "32g")))));
    auto fused = with(memory, "48g");
    fused.members = {"host/test/device/memory/0", "host/test/device/memory/1"};
    fused.policy = "tiered";
    expect(fatal(static_cast<bool>(fuser->offer("device/memory/fused0", fused, [](luban::xbus::Call c) { c.reply("48g"); c.end(); }))));
    expect(fatal(static_cast<bool>(a->offer("service/other", {}))));
    // Whoever needs memory asks for the interface, not for a node.
    auto user = node(r.at, "user");
    const auto found = user->resolve("**", "openhal.memory@0.3");
    expect(fatal(static_cast<bool>(found.has_value())));
    expect(fatal(eq(found->size(), 3u))) << "every memory device, the composite one too";
    expect(static_cast<bool>(std::ranges::all_of(*found, [](const luban::xbus::Resolved& e) {
        return std::ranges::contains(e.interfaces, std::string("openhal.memory@0.3"));
    })));
    expect(eq(user->call("device/memory/fused0")->front(), "48g"));
    // Every node both offers and uses: the one that made the composite uses its members.
    const auto members = fuser->resolve("device/memory/*", "openhal.memory@0.3");
    expect(fatal(static_cast<bool>(members.has_value())));
    expect(eq(members->size(), 3u));
}};

// openbus is an object of its own bus (SPEC.md §8.2): two machines' buses
// are joined by a call, and then what one machine has the other uses -- an
// application on A finds a compute device on B by its interface, gives it
// work and gets the result back (design 2026-10-22 §14a).
UTest Xbus__TwoBusesAreJoinedByACallAndAComputeDeviceIsUsedAcrossThem{"Xbus.TwoBusesAreJoinedByACallAndAComputeDeviceIsUsedAcrossThem", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-BUS-OBJECT"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-join"};
    fs::create_directories(home.root / "a");
    fs::create_directories(home.root / "b");
    Running a(home.root / "a", "host/a");
    Running b(home.root / "b", "host/b");
    // On B: a GPU's driver offers what it computes (here: the sum of the numbers it is given).
    auto gpu = node(b.at, "gpu-driver");
    expect(fatal(static_cast<bool>(gpu->offer("device/gpu/0",
                           {.kind = openbus::EndpointKind::device, .verb = "launch", .effect = "external",
                            .interfaces = {"openhal.compute@0.3"}, .properties = {{"memory", "24g"}}},
                           [](luban::xbus::Call c) {
                               long sum = 0;
                               std::istringstream in(c.body());
                               for (long x; in >> x;) sum += x;
                               c.state(openbus::TaskState::working);
                               c.reply(std::to_string(sum));
                               c.end();
                           }))));
    // On A: the router is an object; joining B's bus is a call to it.
    auto admin = node(a.at, "admin");
    const auto router = admin->resolve("bus/*", "openbus.router@0.3");
    expect(fatal(static_cast<bool>(router.has_value())));
    expect(ge(router->size(), 6u)) << "stats, topology, verbs, links, link, unlink, trace";
    const auto joined = admin->call("bus/link", Json{{"to", b.at.text()}, {"permissions", {{"offer", {"host/b/**"}}}}}.dump());
    expect(fatal(static_cast<bool>(joined.has_value()))) << why(joined);
    // An application on A: a compute device, whatever machine has it.
    auto app = node(a.at, "app");
    std::vector<luban::xbus::Resolved> devices;
    for (int k = 0; k < 50 && devices.empty(); ++k) {
        devices = app->resolve("**", "openhal.compute@0.3").value_or(std::vector<luban::xbus::Resolved>{});
        if (devices.empty()) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(eq(devices.size(), 1u)));
    expect(eq(devices.front().path, "host/b/device/gpu/0"));
    const auto result = app->call(devices.front().path, "1 2 3 4 5");
    expect(fatal(static_cast<bool>(result.has_value()))) << why(result);
    expect(fatal(eq(result->size(), 2u))) << "its task state, then its result";
    expect(eq(result->back(), "15"));
    const auto links = Json::parse(admin->call("bus/links")->front());
    expect(fatal(eq(links.size(), 1u)));
    expect(eq(links[0]["root"], "host/b"));
    // And apart again, by a call.
    expect(fatal(static_cast<bool>(admin->call("bus/unlink", "host/b").has_value())));
    std::this_thread::sleep_for(300ms);
    expect(!static_cast<bool>(app->call("host/b/device/gpu/0", "1", 1s).has_value()));
}};

UTest Xbus__EveryNodeAndTheRouterTellTheirTelemetry{"Xbus.EveryNodeAndTheRouterTellTheirTelemetry", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-TELEMETRY"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-telemetry"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto quiet = luban::xbus::Node::connect({.name = "quiet", .router = r.at, .telemetry = false});
    expect(fatal(static_cast<bool>(quiet.has_value()))) << why(quiet);
    auto client = *quiet;
    expect(fatal(static_cast<bool>(server->offer("service/demo/echo", {}, [](luban::xbus::Call c) { c.reply(c.body()); c.end(); }))));

    // Who can be asked: the router and every node that did not say otherwise.
    const auto told = client->resolve("**", "openbus.telemetry@0.1");
    expect(fatal(static_cast<bool>(told.has_value())));
    std::string server_path;
    bool router = false;
    for (const auto& e : *told) {
        if (e.name == "server") server_path = e.path;
        router = router || e.path == "host/test/bus/telemetry";
        expect(ne(e.name, "quiet"));
    }
    expect(fatal(!static_cast<bool>(server_path.empty())));
    expect(static_cast<bool>(router));
    expect(eq(server_path, "host/test/node/" + server->id() + "/telemetry"));

    const auto ask = [&](const std::string& path, std::string_view request) {
        const auto replies = client->call(path, request);
        if (!replies) throw std::runtime_error(replies.error().message);
        std::string text;
        for (const auto& p : *replies) text += p;
        return Json::parse(text);
    };
    // A node's metrics, profile and trace.
    expect(eq(ask(server_path, "profile on")["profiling"], true));
    for (int k = 0; k < 20; ++k) expect(fatal(static_cast<bool>(client->call("service/demo/echo", "x"))));
    const auto metrics = ask(server_path, "metrics")["metrics"];
    expect(ge(metrics["counters"]["xbus.node.answered"].get<std::uint64_t>(), 20u)) << metrics.dump(1);
    expect(ge(metrics["histograms"]["xbus.node.call_ns"]["count"].get<std::uint64_t>(), 20u));
    expect(gt(metrics["histograms"]["xbus.router.frame_ns"]["count"].get<std::uint64_t>(), 40u));
    const auto trace = ask(server_path, "trace");
    const auto answers = std::ranges::count_if(trace["traceEvents"], [](const Json& e) {
        return e["ph"] == "X" && e["name"] == "answer" && e["cat"] == "xbus.node";
    });
    const auto routed = std::ranges::count_if(trace["traceEvents"], [](const Json& e) {
        return e["ph"] == "X" && e["name"] == "call" && e["cat"] == "xbus.router";
    });
    expect(ge(answers, 20));
    expect(ge(routed, 20));
    expect(eq(ask(server_path, "profile off")["profiling"], false));

    // The router's dump carries what it is; its log is telemetry's, one object a line.
    const auto dump = ask("bus/telemetry", "dump");
    expect(eq(dump["telemetry"], "0.1"));
    const auto self = dump["state"]["xbus.router." + r.router->id()];
    expect(eq(self["topology"]["root"], "host/test")) << dump["state"].dump(1);
    expect(!static_cast<bool>(self["stats"]["endpoints"].empty()));
    bool connect_logged = false;
    for (const auto& line : std::views::split(read_file(home.root / "router.ndjson"), '\n')) {
        const std::string text(line.begin(), line.end());
        if (text.empty()) continue;
        const auto j = Json::parse(text);
        expect(eq(j["component"], "xbus-router"));
        connect_logged = connect_logged || (j["event"] == "connect" && j["level"] == "info");
    }
    expect(static_cast<bool>(connect_logged));

    // An answer larger than a frame (1 MiB) comes in pieces and is whole when joined.
    const std::string pad(300, 'p');
    for (int k = 0; k < 4096; ++k) luban::telemetry::mark("filler", "test", {{"k", k}, {"pad", pad}});
    const auto pieces = client->call(server_path, "recent 4096");
    expect(fatal(static_cast<bool>(pieces.has_value())));
    expect(ge(pieces->size(), 3u));
    std::string whole;
    for (const auto& p : *pieces) whole += p;
    expect(eq(Json::parse(whole)["recent"].size(), 4096u));
    // A request it does not know is answered with the ones it does.
    expect(static_cast<bool>(ask(server_path, "make coffee")["requests"].is_array()));
}};

namespace {

// A stream's other side: each opening echoed on a thread of its own -- bytes
// back upper-cased, a region's reference answered with the sum of its bytes.
struct Echo {
    std::mutex m;
    std::vector<std::jthread> threads;
    std::atomic<bool> read_nothing { false };
    void operator()(luban::xbus::Stream s) {
        std::lock_guard l(m);
        threads.emplace_back([this, s]() mutable {
            if (read_nothing) { while (!s.ended()) std::this_thread::sleep_for(20ms); return; }
            for (;;) {
                auto c = s.read(5s);
                if (!c) return;
                if (c->ref) {
                    auto r = s.region(c->ref->id);
                    std::uint64_t sum = 0;
                    if (r) for (std::uint64_t k = 0; k < c->ref->length; ++k) sum += static_cast<std::uint8_t>(r->bytes()[c->ref->offset + k]);
                    (void)s.write(std::format("sum:{}:{}", c->ref->version, sum));
                    continue;
                }
                std::ranges::transform(c->bytes, c->bytes.begin(), [](char ch) { return static_cast<char>(std::toupper(static_cast<unsigned char>(ch))); });
                if (!s.write(c->bytes)) return;
            }
        });
    }
};

// What the nodes and the router said last (the flight recorder): why a stream ended.
std::string recent() {
    std::string out;
    for (const auto& r : luban::telemetry::recorder().last(40)) out += std::format("  {} {} {}\n", r.category, r.name, r.fields);
    return out;
}

// What the echo answers to a region's references, added up: one sum for a shared region, one for each piece
// of an inline one.
std::uint64_t summed(luban::xbus::Stream& s, std::uint64_t all) {
    std::uint64_t got = 0;
    while (got < all) {
        const auto c = s.read(5s);
        if (!c || !c->bytes.starts_with("sum:")) break;
        got += std::stoull(c->bytes.substr(c->bytes.rfind(':') + 1));
    }
    return got;
}

std::string read_exactly(luban::xbus::Stream& s, std::size_t n) {
    std::string got;
    while (got.size() < n) {
        auto c = s.read(5s);
        if (!c) break;
        got += c->bytes;
    }
    return got;
}

}  // namespace

UTest Xbus__AStreamCarriesBytesWithCreditAndARegionInPlace{"Xbus.AStreamCarriesBytesWithCreditAndARegionInPlace", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, clause{"XBUS-REGION"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-stream"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    Echo echo;
    expect(fatal(static_cast<bool>(server->offer_stream("service/demo/pipe", {}, std::ref(echo), {.window = 64u << 10}))));
    // A megabyte through a 64 KiB window: credit, granted as it is read.
    auto st = client->open("service/demo/pipe", "hello", {.window = 64u << 10});
    expect(fatal(static_cast<bool>(st.has_value()))) << why(st);
    std::string sent(1u << 20, 'a');
    for (std::size_t k = 0; k < sent.size(); k += 97) sent[k] = 'b';
    std::jthread writer([&] { expect(static_cast<bool>(st->write(sent, 10s))); });
    const auto back = read_exactly(*st, sent.size());
    writer.join();
    std::string upper = sent;
    std::ranges::transform(upper, upper.begin(), [](char c) { return static_cast<char>(std::toupper(c)); });
    expect(eq(back.size(), sent.size()));
    expect(static_cast<bool>(back == upper)) << "every byte, in order";
    // A region: 8 MiB both map; a reference is 24 bytes, the bytes read in place.
    auto region = st->create_region(8u << 20);
    expect(fatal(static_cast<bool>(region.has_value()))) << why(region) << "\n" << recent();
    // Shared where memory travels over the local channel; elsewhere it goes inline by
    // itself -- the reference reads the same either way.
    expect(eq(region->shared(), memory_travels(*client))) << "the region is shared where memory travels";
    std::uint64_t sum = 0;
    for (std::size_t k = 0; k < region->size(); ++k) {
        region->bytes()[k] = static_cast<std::byte>(k % 251);
        sum += k % 251;
    }
    expect(fatal(static_cast<bool>(st->send_ref(*region, 0, region->size(), 7))));
    expect(eq(summed(*st, sum), sum));
    st->close();
    // Credit is kept: a side that reads nothing stops a writer at its window.
    echo.read_nothing = true;
    auto stuck = client->open("service/demo/pipe", {}, {});
    expect(fatal(static_cast<bool>(stuck.has_value())));
    expect(!static_cast<bool>(stuck->write(std::string(256u << 10, 'x'), 300ms))) << "past the 64 KiB granted";
    stuck->close();
    // Nothing offered there: the opening fails, said.
    const auto none = client->open("service/demo/nothing", {}, {}, 2s);
    expect(fatal(!static_cast<bool>(none.has_value())));
    std::lock_guard l(echo.m);
    for (auto& t : echo.threads) t.join();
}};

UTest Xbus__ARegionAcrossALinkIsCopiedInline{"Xbus.ARegionAcrossALinkIsCopiedInline", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-REGION"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-region-link"};
    fs::create_directories(home.root / "host");
    fs::create_directories(home.root / "guest");
    std::shared_ptr<luban::xbus::PipeEnd> to_host, to_guest;   // outliving the routers, as above
    std::mutex wire;
    Running host(home.root / "host", "host/test");
    Running guest(home.root / "guest", "host/test/system/m");
    to_guest = guest.router->adopt({.send = [&](std::string_view b) {
        std::lock_guard l(wire);
        if (to_host) to_host->feed(b);
        return true;
    }}, Permissions::all());
    {
        std::lock_guard l(wire);
        to_host = host.router->link({.send = [&](std::string_view b) { to_guest->feed(b); return true; }}, Permissions::under("host/test/system/m"));
    }
    auto inside = node(guest.at, "inside");
    Echo echo;
    expect(fatal(static_cast<bool>(inside->offer_stream("service/demo/pipe", {}, std::ref(echo), {.window = 64u << 10}))));
    auto outside = node(host.at, "outside");
    std::expected<luban::xbus::Stream, luban::xbus::CallError> st = std::unexpected(luban::xbus::CallError{});
    for (int k = 0; k < 50 && !st; ++k) {
        st = outside->open("host/test/system/m/service/demo/pipe", {}, {.window = 64u << 10}, 1s);
        if (!st) std::this_thread::sleep_for(50ms);
    }
    expect(fatal(static_cast<bool>(st.has_value()))) << why(st);
    const auto before = luban::telemetry::metrics().counter("xbus.node.region_fallbacks").value();
    // A pipe carries no memory: the region is inline, each reference its bytes.
    auto region = st->create_region(3u << 20);
    expect(fatal(static_cast<bool>(region.has_value()))) << why(region);
    expect(!static_cast<bool>(region->shared()));
    expect(gt(luban::telemetry::metrics().counter("xbus.node.region_fallbacks").value(), before)) << "the fallback counted";
    std::uint64_t sum = 0;
    for (std::size_t k = 0; k < region->size(); ++k) {
        region->bytes()[k] = static_cast<std::byte>((k * 7) % 256);
        sum += (k * 7) % 256;
    }
    expect(fatal(static_cast<bool>(st->send_ref(*region, 0, region->size(), 1))));
    // In pieces no larger than what the other side grants, which is less than the region.
    expect(eq(summed(*st, sum), sum));
    st->close();
    {
        std::lock_guard l(echo.m);
        for (auto& t : echo.threads) t.join();
    }
    // The routers stop before the pipe they move bytes through goes.
    for (auto* r : {&host, &guest}) {
        r->stop = true;
        r->thread.join();
    }
}};

// What was written before a stream was closed arrives before its end, however much of it is still on its way.
UTest Xbus__AStreamsEndComesAfterWhatWasWritten{"Xbus.AStreamsEndComesAfterWhatWasWritten", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-end"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    const std::string sent(3u << 20, 'x');
    expect(fatal(static_cast<bool>(server->offer_stream("service/demo/all", {}, [&](luban::xbus::Stream st) {
        std::thread([st = std::move(st), &sent]() mutable {
            static_cast<void>(st.write(sent, 10s));
            st.close();
        }).detach();
    }, {.window = 4u << 20}))));
    for (int k = 0; k < 5; ++k) {
        auto st = client->open("service/demo/all", {}, {.window = 4u << 20});
        expect(fatal(static_cast<bool>(st.has_value()))) << why(st);
        std::size_t got = 0;
        while (const auto chunk = st->read(10s)) got += chunk->bytes.size();
        expect(eq(got, sent.size()));
    }
}};

// Taken, written to and closed before whoever opened it looks: it was open, and gives what was written.
UTest Xbus__AStreamClosedAtOnceWasOpenAllTheSame{"Xbus.AStreamClosedAtOnceWasOpenAllTheSame", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-brief"};
    Running r(home.root);
    auto server = node(r.at, "server");
    auto client = node(r.at, "client");
    expect(fatal(static_cast<bool>(server->offer_stream("service/demo/brief", {}, [](luban::xbus::Stream st) {
        static_cast<void>(st.write("all of it", 10s));
        st.close();
    }))));
    for (int k = 0; k < 200; ++k) {
        auto st = client->open("service/demo/brief");
        expect(fatal(static_cast<bool>(st.has_value()))) << why(st) << " after " << k;
        std::string got;
        while (const auto chunk = st->read(10s)) got += chunk->bytes;
        expect(fatal(eq(got, std::string{"all of it"}))) << "after " << k;
    }
}};

// A frame begun is finished before any other (design 2026-10-22 §6.2): over
// a socket that takes a few KiB a write (macOS's 8 KiB buffer), a control
// frame queued while a bulk one is half written waits for it -- between its
// pieces it would put the reader out of frame ("bad magic", a lost router).
UTest Xbus__AFrameBegunIsFinishedBeforeAnyOther{"Xbus.AFrameBegunIsFinishedBeforeAnyOther", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-STREAM"}, [] {
    struct Trickle final : luban::xbus::detail::Channel {
        std::string* sink;
        explicit Trickle(std::string* s) : sink(s) {}
        const luban::xbus::detail::backend::Handle* waitable() const override { return nullptr; }
        std::optional<luban::xbus::detail::backend::Received> read(std::span<char>) override { return std::nullopt; }
        long write(std::string_view b, std::span<luban::xbus::detail::backend::Handle>) override {
            const auto n = std::min<std::size_t>(b.size(), 3000);
            sink->append(b.substr(0, n));
            return static_cast<long>(n);
        }
        bool carries(const luban::xbus::detail::backend::Handle&) const override { return false; }
        std::string identity() const override { return {}; }
        std::string transport() const override { return "trickle"; }
    };
    std::string wire;
    luban::xbus::detail::Conn c(std::make_unique<Trickle>(&wire));
    const auto frame = [](std::uint32_t ch, openbus::Priority p, std::size_t size) {
        return openbus::Frame{.kind = static_cast<std::uint8_t>(openbus::Kind::stream_data), .flags = openbus::with_priority(0, p),
                              .channel = ch, .payload = std::string(size, static_cast<char>('a' + ch))};
    };
    c.push(frame(1, openbus::Priority::bulk, 20000));
    c.push(frame(2, openbus::Priority::bulk, 5000));
    for (int k = 0; k < 2; ++k) expect(fatal(static_cast<bool>(c.flush())));   // the first bulk frame half written (the socket "full")
    c.push(frame(3, openbus::Priority::control, 10));
    for (int k = 0; k < 40 && c.pending(); ++k) expect(fatal(static_cast<bool>(c.flush())));
    expect(fatal(!static_cast<bool>(c.pending())));
    openbus::Decoder d;
    d.feed(wire);
    std::vector<std::uint32_t> order;
    for (;;) {
        auto f = d.next();
        expect(fatal(static_cast<bool>(f.has_value()))) << why(f);
        if (!*f) break;
        const char mine = static_cast<char>('a' + (*f)->channel);
        expect(static_cast<bool>(std::ranges::all_of((*f)->payload, [&](char ch) { return ch == mine; }))) << "frame " << (*f)->channel << " holds another's bytes";
        order.push_back((*f)->channel);
    }
    // The begun one whole, then control before the remaining bulk.
    expect(eq(order, (std::vector<std::uint32_t>{1, 3, 2})));
}};

// One router has a name: a second is refused while the first runs, and takes it once it has gone.
UTest Xbus__OneRouterHasAName{"Xbus.OneRouterHasAName", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-one"};
    const luban::xbus::Address at{"local", (home.root / "router.sock").string()};
    const luban::xbus::RouterOptions o{.root = "host/test", .listen = {at}, .permissions = Permissions::all()};
    {
        Running first(home.root);
        auto client = node(at, "client");
        luban::xbus::Router second(o);
        const auto refused = second.listen();
        expect(!static_cast<bool>(refused)) << "a router already answers there";
        expect(static_cast<bool>(client->ping())) << "and the first is as it was";
    }
    luban::xbus::Router next(o);
    const auto heard = next.listen();
    expect(static_cast<bool>(heard)) << why(heard);
}};

// Handles beside a call and beside its answer, each once and in order. Here memory: what every backend that
// passes any passes.
UTest Xbus__HandlesTravelWithACallAndItsAnswer{"Xbus.HandlesTravelWithACallAndItsAnswer", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-HANDLES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    namespace sys = luban::xbus::detail::backend;
    const Home home{"xbus-handles"};
    Running r(home.root);
    auto server = node(r.at, "server"), client = node(r.at, "client");
    if (!memory_travels(*client)) skip("this system's local channel carries no memory");
    constexpr std::size_t size = 4096;
    const auto memory = [&](std::string_view of) {
        std::vector<luban::xbus::Handle> made;
        for (const char c : of) {
            auto s = sys::create_shared("xbus-test", size);
            expect(fatal(static_cast<bool>(s)));
            std::ranges::fill(std::span(s->data, size), static_cast<std::byte>(c));
            made.push_back(std::move(s->handle));
            sys::unmap(*s);
        }
        return made;
    };
    const auto letters = [&](std::vector<luban::xbus::Handle> handles) {
        std::string read;
        for (auto& h : handles) {
            auto s = sys::map_shared(std::move(h), size);
            read += s ? static_cast<char>(s->data[size - 1]) : '?';
            if (s) sys::unmap(*s);
        }
        return read;
    };
    std::string brought;
    expect(fatal(static_cast<bool>(server->offer("service/echo", {}, [&](luban::xbus::Call c) {
        brought = letters(c.take_handles());
        c.reply_with("two", memory("xy"));
        c.reply_with("none", {});
        c.end();
    }))));
    // A frame larger than what is received at a time: its handles are still its own.
    auto said = client->call_with("service/echo", std::string(300'000, 'b'), memory("abc"));
    expect(fatal(static_cast<bool>(said))) << why(said);
    expect(eq(brought, "abc"));
    expect(fatal(eq(said->size(), 2u)));
    expect(eq(letters(std::move((*said)[0].handles)), "xy"));
    expect((*said)[1].handles.empty());
    // One message says at most sixteen (openbus SPEC.md 4.3).
    expect(!static_cast<bool>(client->call_with("service/echo", "", memory("abcdefghijklmnopq"))));
}};

// A name with a place of its own (a run's): what connects through it is placed there whatever it says,
// and leaves with the name.
UTest Xbus__ANamePlacesItsNodesAndTakesThemWithIt{"Xbus.ANamePlacesItsNodesAndTakesThemWithIt", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-place"};
    Running r(home.root);
    auto host = node(r.at, "host");
    const auto name = [&](int run) { return luban::xbus::Address{"local", (home.root / std::format("run{}", run)).string()}; };
    for (const int run : {1, 2}) expect(fatal(static_cast<bool>(r.router->listen(name(run), std::format("run/{}", run), Permissions::all()))));
    auto one = node(name(1), "run"), two = node(name(2), "run");
    expect(eq(one->root(), "host/test/run/1"));
    expect(eq(two->root(), "host/test/run/2"));
    expect(static_cast<bool>(one->offer("inside/start", {}, [](luban::xbus::Call c) { c.reply("1"); c.end(); })));
    expect(static_cast<bool>(two->offer("inside/start", {}, [](luban::xbus::Call c) { c.reply("2"); c.end(); })));
    expect(!static_cast<bool>(one->offer("host/test/run/2/inside/ended"))) << "one run is not another";
    for (const int run : {1, 2}) {
        const auto said = host->call(std::format("run/{}/inside/start", run));
        expect(fatal(static_cast<bool>(said)));
        expect(eq(said->front(), std::to_string(run)));
    }
    // The router was restarted, or only its name: a node comes back to the name.
    r.router->forget(name(1));
    for (int k = 0; k < 100 && one->connected(); ++k) std::this_thread::sleep_for(20ms);
    expect(!one->connected());
    expect(!static_cast<bool>(host->call("run/1/inside/start", {}, 2s)));
    expect(static_cast<bool>(host->call("run/2/inside/start"))) << "the other is as it was";
    expect(static_cast<bool>(r.router->listen(name(1), "run/1", Permissions::all())));
    for (int k = 0; k < 250 && !one->connected(); ++k) std::this_thread::sleep_for(20ms);
    expect(one->connected()) << "it finds the name again";
    for (int k = 0; k < 100 && !host->call("run/1/inside/start", {}, 2s); ++k) std::this_thread::sleep_for(20ms);
    expect(static_cast<bool>(host->call("run/1/inside/start"))) << "and says again what it offers";
}};

// What a node may not call it is not told of either, and the router's own endpoints are among it.
UTest Xbus__ANodeIsToldOfWhatItMayCall{"Xbus.ANodeIsToldOfWhatItMayCall", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-allowed"};
    Running r(home.root);
    auto host = node(r.at, "host");
    const luban::xbus::Address name{"local", (home.root / "run1").string()};
    expect(fatal(static_cast<bool>(r.router->listen(name, "run/1", Permissions::under("host/test/run/1")))));
    auto one = node(name, "run");
    expect(static_cast<bool>(host->offer("runs/list", {}, [](luban::xbus::Call c) { c.end(); })));
    expect(static_cast<bool>(host->offer("run/1/outside/list", {}, [](luban::xbus::Call c) { c.reply("1"); c.end(); })));
    for (const auto own : {"bus/topology", "bus/stats", "bus/verbs", "bus/links", "bus/telemetry"}) {
        const auto said = one->call(std::format("host/test/{}", own), "{}");
        expect(fatal(!static_cast<bool>(said))) << own;
        expect(eq(said.error().code, openbus::ErrorCode::denied)) << own;
        expect(static_cast<bool>(host->call(own, "{}"))) << own;
    }
    expect(static_cast<bool>(one->call("outside/list")));
    const auto seen = one->resolve("**");
    expect(fatal(static_cast<bool>(seen)));
    expect(std::ranges::contains(*seen, "host/test/run/1/outside/list", &luban::xbus::Resolved::path));
    for (const auto& s : *seen) expect(s.path.starts_with("host/test/run/1/")) << s.path;
    const auto all = host->resolve("**");
    expect(fatal(static_cast<bool>(all)));
    expect(std::ranges::contains(*all, "host/test/runs/list", &luban::xbus::Resolved::path));
}};

// Whoever made the connection wrote down what the other end may do; one of which nothing is written may do nothing, and is told nothing.
UTest Xbus__WhatIsNotPermittedIsNot{"Xbus.WhatIsNotPermittedIsNot", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-PERMISSIONS"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-permitted"};
    Running r(home.root);
    auto host = node(r.at, "host");
    expect(static_cast<bool>(host->offer("service/open", {}, [](luban::xbus::Call c) { c.reply("1"); c.end(); })));
    expect(static_cast<bool>(host->offer("service/shut", {}, [](luban::xbus::Call c) { c.reply("1"); c.end(); })));
    const auto name = [&](std::string_view of) { return luban::xbus::Address{"local", (home.root / of).string()}; };
    const auto denied = [](const auto& answer) { return !answer && answer.error().code == openbus::ErrorCode::denied; };
    expect(fatal(static_cast<bool>(r.router->listen(name("none"), {}))));
    auto none = node(name("none"), "none");
    expect(none->connected() && static_cast<bool>(none->ping())) << "it is there, and may say so";
    for (const auto* path : {"service/open", "bus/topology", "bus/link", "nothing/is/here"}) expect(denied(none->call(path)) || std::string_view{path} == "nothing/is/here") << path;
    expect(denied(none->offer("service/mine", {}, [](luban::xbus::Call) {})));
    expect(none->resolve("**").value().empty());
    std::atomic<int> heard{0};
    none->subscribe("**", [&](const luban::xbus::Message&) { ++heard; });
    none->on_broadcast([&](const luban::xbus::Message&) { ++heard; });
    std::atomic<int> by_host{0};
    host->subscribe("topic/**", [&](const luban::xbus::Message&) { ++by_host; });
    host->on_broadcast([&](const luban::xbus::Message&) { ++by_host; });
    static_cast<void>(none->publish("topic/x", "from none")), static_cast<void>(none->broadcast("from none"));
    static_cast<void>(host->publish("topic/x", "from host")), static_cast<void>(host->broadcast("from host"));

    // Some: each thing by itself. A subscription carries what it names and may be subscribed to.
    expect(fatal(static_cast<bool>(r.router->listen(name("some"), {}, {.call = {"service/open"}, .subscribe = {"topic/open/**"}, .publish = {"topic/said"}}))));
    auto some = node(name("some"), "some");
    expect(static_cast<bool>(some->call("service/open")));
    expect(denied(some->call("service/shut")) && denied(some->offer("service/mine", {}, [](luban::xbus::Call) {})));
    const auto seen = some->resolve("**").value();
    expect(eq(seen.size(), 1uz)) << "of what it may use";
    std::mutex lock;
    std::vector<std::string> topics;
    some->subscribe("topic/**", [&](const luban::xbus::Message& m) { const std::scoped_lock held{lock}; topics.push_back(m.path); });
    static_cast<void>(some->ping());
    for (const auto* topic : {"topic/shut", "topic/open", "topic/open/a"}) static_cast<void>(host->publish(topic, "x"));
    static_cast<void>(some->publish("topic/said", "by some")), static_cast<void>(some->publish("topic/other", "by some"));
    for (int k = 0; k < 100 && by_host < 5; ++k) std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(100ms);
    {
        const std::scoped_lock held{lock};
        expect(eq(topics, (std::vector<std::string>{"host/test/topic/open", "host/test/topic/open/a"})));
    }
    expect(eq(by_host.load(), 5)) << "its own topic/x, the three, and topic/said; nothing of what was not permitted";
    expect(eq(heard.load(), 0)) << "whoever may do nothing hears nothing";
}};

// Of two routers that are joined each says for itself what the other's nodes may do, and what is said in its name.
UTest Xbus__ALinkBringsWhatItMayAndNoMore{"Xbus.ALinkBringsWhatItMayAndNoMore", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-PERMISSIONS"}, clause{"XBUS-LINK"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-linked"};
    fs::create_directories(home.root / "a");
    fs::create_directories(home.root / "b");
    std::shared_ptr<luban::xbus::PipeEnd> to_a, to_b;
    std::mutex wire;
    Running a(home.root / "a", "host/a"), b(home.root / "b", "host/b");
    // `b` lets `a` call one service; `a` lets `b` offer that one, and publish one topic.
    to_b = b.router->adopt({.send = [&](std::string_view bytes) {
        const std::scoped_lock held{wire};
        if (to_a) to_a->feed(bytes);
        return true;
    }}, {.call = {"service/open"}, .subscribe = {"topic/news", "topic/more"}});
    {
        const std::scoped_lock held{wire};
        to_a = a.router->link({.send = [&](std::string_view bytes) { to_b->feed(bytes); return true; }}, {.offer = {"host/b/service/**"}, .publish = {"host/b/topic/news"}});
    }
    auto on_a = node(a.at, "on a"), on_b = node(b.at, "on b");
    const auto answers = [](luban::xbus::Call c) { c.reply("b"); c.end(); };
    expect(static_cast<bool>(on_a->offer("service/of-a", {}, answers)));
    for (const auto* path : {"service/open", "service/shut", "device/gpu/0"}) expect(static_cast<bool>(on_b->offer(path, {}, answers))) << path;
    std::atomic<int> news{0}, others{0};
    on_a->subscribe("**", [&](const luban::xbus::Message& m) { if (m.path.starts_with("host/b/")) ++(m.path == "host/b/topic/news" ? news : others); });
    std::vector<luban::xbus::Resolved> seen;
    for (int k = 0; k < 100 && seen.empty(); ++k, std::this_thread::sleep_for(20ms)) seen = on_a->resolve("host/b/**").value_or(std::vector<luban::xbus::Resolved>{});
    std::this_thread::sleep_for(100ms);
    seen = on_a->resolve("host/b/**").value();
    expect(fatal(eq(seen.size(), 1uz))) << "of the other's it is told what it may call";
    expect(eq(seen.front().path, "host/b/service/open"));
    expect(static_cast<bool>(on_a->call("host/b/service/open")));
    expect(!static_cast<bool>(on_a->call("host/b/service/shut", {}, 1s)));
    expect(on_b->resolve("host/a/**").value().empty()) << "and the other is told of nothing";
    expect(!static_cast<bool>(on_b->call("host/a/service/of-a", {}, 1s)));
    for (const auto* topic : {"topic/news", "topic/more", "topic/secret"}) static_cast<void>(on_b->publish(topic, "x"));
    for (int k = 0; k < 100 && news == 0; ++k) std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(100ms);
    expect(eq(news.load(), 1));
    expect(eq(others.load(), 0)) << "neither what the other keeps to itself, nor what this one does not take from it";
}};

// What one node holds, and what comes through one name, is bounded: the others find room.
UTest Xbus__OneNodeHoldsSoMuchAndNoMore{"Xbus.OneNodeHoldsSoMuchAndNoMore", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-holds"};
    Running r(home.root, "host/test", 8, 3);
    const luban::xbus::Address door{"local", (home.root / "run0").string()};
    expect(fatal(static_cast<bool>(r.router->listen(door, "run/0", Permissions::all()))));
    auto greedy = luban::xbus::RawConnection::connect(door);
    expect(fatal(static_cast<bool>(greedy)));
    openbus::Decoder from;
    // The answer on a channel; nothing where none comes in a moment.
    const auto says = [&](openbus::Kind k, std::uint32_t channel, std::string payload) -> std::optional<openbus::Frame> {
        expect((*greedy)->send(openbus::encode({.kind = static_cast<std::uint8_t>(k), .codec = static_cast<std::uint16_t>(openbus::Codec::fields), .channel = channel, .payload = std::move(payload)})));
        for (const auto until = std::chrono::steady_clock::now() + 300ms; std::chrono::steady_clock::now() < until;) {
            const auto bytes = (*greedy)->receive(20ms);
            if (!bytes) return std::nullopt;
            from.feed(*bytes);
            for (auto f = from.next(); f && *f; f = from.next())
                if ((*f)->channel == channel) return **f;
        }
        return std::nullopt;
    };
    const auto is_full = [](const std::optional<openbus::Frame>& f) { return f && f->is(openbus::Kind::error) && openbus::Fields::decode(f->payload)->value("code") == "queue-full"; };
    expect(says(openbus::Kind::hello, 0, openbus::Fields{{"node", "greedy"}, {"name", "greedy"}}.encode()).has_value());
    auto other = node(r.at, "other");
    expect(static_cast<bool>(other->offer("service/slow", {}, [](luban::xbus::Call) {})));
    for (std::uint32_t k = 0; k < 9; ++k) {
        const auto offered = says(openbus::Kind::offer, 100 + k, openbus::Fields{{"path", std::format("service/of/{}", k)}}.encode());
        expect(fatal(offered.has_value())) << k;
        expect(eq(is_full(offered), k == 8)) << k;
    }
    expect(!is_full(says(openbus::Kind::offer, 120, openbus::Fields{{"path", "service/of/0"}}.encode()))) << "what it has it may say again";
    for (std::uint32_t k = 0; k < 9; ++k) {
        expect(eq(is_full(says(openbus::Kind::subscribe, 200 + k, openbus::address(openbus::Fields{{"pattern", "topic/none"}}, {}))), k == 8)) << k;
        expect(eq(is_full(says(openbus::Kind::call, 300 + k, openbus::address(openbus::Fields{{"path", "host/test/service/slow"}}, {}))), k == 8)) << k;
    }
    expect(static_cast<bool>(other->ping()));
    // Whoever the router works for holds what it needs: one that has a door for each of many runs has names for each.
    for (int k = 0; k < 20; ++k) expect(static_cast<bool>(other->offer(std::format("service/more/{}", k), {}, [](luban::xbus::Call) {}))) << k;
    // Of the connections through a name.
    const luban::xbus::Address name{"local", (home.root / "run1").string()};
    expect(fatal(static_cast<bool>(r.router->listen(name, "run/1", Permissions::all()))));
    std::vector<std::unique_ptr<luban::xbus::RawConnection>> many;
    int here = 0;
    for (int k = 0; k < 6; ++k) {
        auto one = luban::xbus::RawConnection::connect(name);
        if (!one || !(*one)->send(openbus::encode({.kind = static_cast<std::uint8_t>(openbus::Kind::hello), .codec = static_cast<std::uint16_t>(openbus::Codec::fields), .payload = openbus::Fields{{"name", "one"}}.encode()}))) continue;
        for (int i = 0; i < 25; ++i) {
            const auto bytes = (*one)->receive(20ms);
            if (!bytes) break;
            if (!bytes->empty()) { ++here; break; }
        }
        many.push_back(std::move(*one));
    }
    expect(eq(here, 3)) << "so many are answered";
    expect(static_cast<bool>(node(r.at, "another")->ping())) << "and others are";
}};

// One that is placed is heard in its place.
UTest Xbus__ABroadcastStaysInItsPlace{"Xbus.ABroadcastStaysInItsPlace", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-heard"};
    Running r(home.root);
    const auto name = [&](int run) { return luban::xbus::Address{"local", (home.root / std::format("run{}", run)).string()}; };
    for (const int run : {1, 2}) expect(fatal(static_cast<bool>(r.router->listen(name(run), std::format("run/{}", run), Permissions::all()))));
    auto host = node(r.at, "host"), one = node(name(1), "one"), beside = node(name(1), "beside"), other = node(name(2), "other");
    std::atomic<int> by_host{0}, by_beside{0}, by_other{0};
    host->on_broadcast([&](const luban::xbus::Message&) { ++by_host; });
    beside->on_broadcast([&](const luban::xbus::Message&) { ++by_beside; });
    other->on_broadcast([&](const luban::xbus::Message&) { ++by_other; });
    expect(static_cast<bool>(one->broadcast("from one")));
    for (int k = 0; k < 100 && by_beside == 0; ++k) std::this_thread::sleep_for(10ms);
    std::this_thread::sleep_for(100ms);
    expect(eq(by_beside.load(), 1) && eq(by_host.load(), 0) && eq(by_other.load(), 0));
}};

// Whatever a program sends, the router goes on and serves the others.
UTest Xbus__NoFrameEndsTheRouter{"Xbus.NoFrameEndsTheRouter", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-any-frame"};
    Running r(home.root);
    const luban::xbus::Address name{"local", (home.root / "run1").string()};
    expect(fatal(static_cast<bool>(r.router->listen(name, "run/1"))));
    auto other = node(r.at, "other");
    expect(static_cast<bool>(other->offer("service/echo", {}, [](luban::xbus::Call c) { c.reply(c.body()); c.end(); })));
    std::mt19937 random {20261224};
    const auto one_of = [&](const auto& all) { return std::string{all[random() % std::size(all)]}; };
    const auto word = [&] {
        static constexpr std::string_view words[] = {"service/echo", "host/test/bus/topology", "host/test/bus/telemetry", "host/test/run/1/x", "run/1/x", "**", "*", "a/*/b", "/", "", "host", "bus/stats", "topic/t", "service", "topic", "stream", "1", "-1", "99999999999999999999", "link", "odd\xff\xfe", "node", "host/test/run/1/bus/trace"};
        std::string out = one_of(words);
        if (random() % 8 == 0) out += std::string(random() % 300, static_cast<char>(random() % 256));
        return out;
    };
    const auto fields = [&] {
        static constexpr std::string_view keys[] = {"path", "pattern", "kind", "name", "node", "actor", "feature", "scope", "retained", "via", "interface", "credit", "bytes", "code", "root", "router", "from", "verb", "effect", "input"};
        openbus::Fields out;
        for (auto n = random() % 6; n > 0; --n) out.add(one_of(keys), word());
        return out;
    };
    std::unique_ptr<luban::xbus::RawConnection> c;
    for (int round = 0; round < 6000; ++round) {
        if (!c) {
            auto made = luban::xbus::RawConnection::connect(round % 2 == 0 ? r.at : name);
            expect(fatal(static_cast<bool>(made))) << round;
            c = std::move(*made);
            if (random() % 8 != 0) static_cast<void>(c->send(openbus::encode({.kind = static_cast<std::uint8_t>(openbus::Kind::hello), .codec = static_cast<std::uint16_t>(openbus::Codec::fields), .payload = fields().encode()})));
        }
        openbus::Frame f {.kind = static_cast<std::uint8_t>(random() % (openbus::kLastKind + 3)), .flags = static_cast<std::uint16_t>(random() % 4 == 0 ? random() : 0), .codec = static_cast<std::uint16_t>(random() % 3),
                          .channel = static_cast<std::uint32_t>(random() % 6), .payload = {}};
        f.flags &= static_cast<std::uint16_t>(~openbus::flag::descriptors);
        switch (random() % 3) {
            case 0: f.payload = fields().encode(); break;
            case 1: f.payload = openbus::address(fields(), word()); break;
            default: for (auto n = random() % 40; n > 0; --n) f.payload += static_cast<char>(random() % 256);
        }
        auto bytes = openbus::encode(f);
        if (random() % 40 == 0) bytes[random() % bytes.size()] = static_cast<char>(random() % 256);
        if (!c->send(bytes) || (round % 16 == 0 && !c->receive(0ms)) || random() % 200 == 0) c.reset();
        if (round % 500 == 499) {
            const auto said = other->call("service/echo", "still here", 5s);
            expect(fatal(static_cast<bool>(said))) << round << ": " << why(said);
        }
    }
    for (const auto* what : {"bus/stats", "bus/topology", "bus/verbs", "bus/telemetry"}) expect(static_cast<bool>(other->call(what))) << what;
}};

// A side that reads nothing keeps its own bytes waiting and nobody else's.
UTest Xbus__ANodeThatReadsNothingHoldsNoOther{"Xbus.ANodeThatReadsNothingHoldsNoOther", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-deaf"};
    Running r(home.root);
    auto deaf = luban::xbus::RawConnection::connect(r.at);
    expect(fatal(static_cast<bool>(deaf)));
    const auto say = [&](openbus::Kind k, std::uint32_t channel, std::string payload) {
        return (*deaf)->send(openbus::encode({.kind = static_cast<std::uint8_t>(k), .codec = static_cast<std::uint16_t>(openbus::Codec::fields),
                                              .channel = channel, .payload = std::move(payload)}));
    };
    expect(say(openbus::Kind::hello, 0, openbus::Fields{{"node", "deaf"}, {"name", "deaf"}}.encode()));
    expect(say(openbus::Kind::subscribe, 1, openbus::address(openbus::Fields{{"pattern", "topic/loud"}}, {})));
    auto loud = node(r.at, "loud"), other = node(r.at, "other");
    expect(static_cast<bool>(loud->offer("topic/loud", {.kind = openbus::EndpointKind::topic})));
    expect(static_cast<bool>(other->offer("service/quick", {}, [](luban::xbus::Call c) { c.reply("here"); c.end(); })));
    std::this_thread::sleep_for(100ms);
    // Four megabytes nobody takes: far past what any connection holds, well below where the router lets go.
    for (int k = 0; k < 64; ++k) expect(loud->publish("topic/loud", std::string(64u << 10, 'x')));
    for (int k = 0; k < 20; ++k) {
        const auto began = std::chrono::steady_clock::now();
        const auto said = loud->call("service/quick", {}, 5s);
        expect(fatal(static_cast<bool>(said))) << why(said);
        expect(lt(std::chrono::steady_clock::now() - began, 2s));
    }
    // It is not lost for it: once it reads, everything is there in order.
    std::size_t bytes = 0;
    while (bytes < 4u << 20) {
        const auto got = (*deaf)->receive(5s);
        expect(fatal(got && !got->empty())) << bytes;
        bytes += got->size();
    }
}};

// A system's socket (design 2026-10-24 §3.3): asked for by the owner's side
// (bus/system), it places whoever connects through it under the system's
// path -- what it says of itself does not count: it cannot offer or publish
// as the host or another system, nor be a link; it may still use the host's.
UTest Xbus__ASystemsSocketPlacesItsNodesUnderTheSystem{"Xbus.ASystemsSocketPlacesItsNodesUnderTheSystem", tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-BUS-DESKTOP"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    const Home home{"xbus-system-socket"};
    const auto at = luban::xbus::Address{"local", (home.root / "router.sock").string()};
    auto router = std::make_unique<luban::xbus::Router>(luban::xbus::RouterOptions{.root = "host/test", .listen = {at}, .permissions = Permissions::all(), .log = home.root / "router.ndjson",
                                                                     .systems = {.dir = home.root / "systems", .permissions = Permissions::all()}});
    expect(fatal(static_cast<bool>(router->listen())));
    std::atomic<bool> stop{false};
    std::jthread running([&] { router->run(stop); });
    struct Stop { std::atomic<bool>& s; ~Stop() { s = true; } } stop_at_end{stop};
    auto host = node(at, "luban");
    expect(fatal(static_cast<bool>(host->offer("device/display/0", {.verb = "describe", .effect = "read"}, [](luban::xbus::Call c) { c.reply("a display"); c.end(); }))));
    const auto opened = host->call("bus/system", "box");
    expect(fatal(static_cast<bool>(opened))) << why(opened);
    const auto answer = Json::parse(opened->front());
    expect(eq(answer["root"], "host/test/system/box"));
    expect(fatal(static_cast<bool>(fs::exists(answer["socket"].get<std::string>()))));
    // Again: the same socket.
    expect(eq(Json::parse(host->call("bus/system", "box")->front())["socket"], answer["socket"]));
    expect(!static_cast<bool>(host->call("bus/system", "../x"))) << "a name that is not a path segment";

    auto inside = node(luban::xbus::Address{"unix", answer["socket"].get<std::string>()}, "xdesk");
    expect(eq(inside->root(), "host/test/system/box"));
    expect(fatal(static_cast<bool>(inside->offer("service/xdesk/state", {}, [](luban::xbus::Call c) { c.reply("{}"); c.end(); }))));
    // Its own endpoints, its telemetry included, are under the system.
    const auto found = host->resolve("host/test/system/box/**");
    expect(fatal(static_cast<bool>(found)));
    expect(eq(found->size(), 2u));
    expect(static_cast<bool>(std::ranges::any_of(*found, [](const luban::xbus::Resolved& r) { return r.path == "host/test/system/box/service/xdesk/state"; })));
    expect(static_cast<bool>(std::ranges::all_of(*found, [](const luban::xbus::Resolved& r) { return r.path.starts_with("host/test/system/box/"); })));
    // Not the host's to offer from inside, nor another system's.
    const auto evil = inside->offer("host/test/device/display/1");
    expect(fatal(!static_cast<bool>(evil)));
    expect(eq(evil.error().code, openbus::ErrorCode::denied));
    expect(!static_cast<bool>(inside->offer("host/test/system/other/service/x")));
    // But it uses what the host offers, and the host what it offers.
    const auto display = inside->call("host/test/device/display/0");
    expect(fatal(static_cast<bool>(display))) << why(display);
    expect(eq(display->front(), "a display"));
    expect(static_cast<bool>(host->call("host/test/system/box/service/xdesk/state")));
    // It cannot open sockets for others.
    expect(!static_cast<bool>(inside->call("host/test/bus/system", "other")));
    inside->close();
    host->close();
}};
