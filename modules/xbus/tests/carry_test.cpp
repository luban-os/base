// A connection over a stream that something else carries: what is permitted crosses it, one that is slow holds up nobody, and
// either end may go at any moment.
import std;
import luban.xbus.node;
import luban.xbus.router;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
using namespace luban::xbus;
namespace fs = std::filesystem;

namespace {

constexpr bool native_windows = fs::path::preferred_separator == '\\';

struct Bus {
    fs::path                root;
    Address                 at;
    std::atomic<bool>       stop { false };
    std::unique_ptr<Router> router;
    std::jthread            runs;

    explicit Bus(std::string_view name) : root(fs::temp_directory_path() / std::format("carry-{:x}", std::random_device{}())), at("local", (root / "router.sock").string()) {
        fs::create_directories(root);
        router = std::make_unique<Router>(RouterOptions{.root = std::format("host/{}", name), .listen = {at}, .permissions = Permissions::all()});
        if (const auto listens = router->listen(); !listens) throw std::runtime_error(listens.error());
        runs = std::jthread{[this] { router->run(stop); }};
    }
    void ends() {
        stop = true;
        if (runs.joinable()) runs.join();
        router.reset();
    }
    ~Bus() {
        ends();
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    std::shared_ptr<Node> node(std::string name) const { return Node::connect({.name = std::move(name), .router = at, .telemetry = false}).value(); }
};

// Two ends of a stream, each of which waits as a connection does.
struct Wire {
    struct Way {
        std::mutex              lock;
        std::condition_variable changed;
        std::string             bytes;
        bool                    over { false };
    };
    std::shared_ptr<Way> there { std::make_shared<Way>() }, back { std::make_shared<Way>() };
    std::size_t          holds { 1u << 20 };    // so much is on its way at most

    Carrier end(bool other) const {
        const auto in = other ? there : back, out = other ? back : there;
        return {.read = [in](std::span<char> into, std::chrono::milliseconds most) -> std::optional<std::size_t> {
                    std::unique_lock held{in->lock};
                    in->changed.wait_for(held, most, [&] { return in->over || !in->bytes.empty(); });
                    if (in->bytes.empty()) return in->over ? std::nullopt : std::optional{0uz};
                    const auto n = std::min(into.size(), in->bytes.size());
                    std::ranges::copy_n(in->bytes.begin(), static_cast<std::ptrdiff_t>(n), into.begin());
                    in->bytes.erase(0, n);
                    in->changed.notify_all();
                    return n;
                },
                .write = [out, holds = holds](std::string_view bytes) {
                    std::unique_lock held{out->lock};
                    out->changed.wait(held, [&] { return out->over || out->bytes.size() < holds; });
                    if (out->over) return false;
                    out->bytes += bytes;
                    out->changed.notify_all();
                    return true;
                },
                .end = [in, out] {
                    for (const auto& way : {in, out}) {
                        const std::scoped_lock held{way->lock};
                        way->over = true;
                        way->changed.notify_all();
                    }
                }};
    }
};

bool eventually(const std::function<bool()>& is, int most = 1000) {
    for (int k = 0; k < most && !is(); ++k) std::this_thread::sleep_for(10ms);
    return is();
}

}  // namespace

UTest Carry__TwoBusesMeetOverAnyStream{"Carry.TwoBusesMeetOverAnyStream", clause{"XBUS-CARRY"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    Bus  a{"a"}, b{"b"};
    Wire wire;
    std::atomic<int> over{0};
    std::jthread on_b{[&] { carry(*b.router, wire.end(true), {.call = {"service/open"}}), ++over; }};
    std::jthread on_a{[&] { carry(*a.router, wire.end(false), {.offer = {"host/b/service/**"}}, Side::opened), ++over; }};
    auto asks = a.node("asks"), answers = b.node("answers");
    expect(static_cast<bool>(answers->offer("service/open", {}, [](Call c) { c.reply(c.body()); c.end(); })));
    expect(static_cast<bool>(answers->offer("service/shut", {}, [](Call c) { c.reply(c.body()); c.end(); })));
    const std::string large(300'000, 'x');
    expect(fatal(eventually([&] { return asks->call("host/b/service/open", large, 1s).has_value(); })));
    for (int k = 0; k < 200; ++k) expect(eq(asks->call("host/b/service/open", large).value().front().size(), large.size())) << k;
    expect(!asks->call("host/b/service/shut", {}, 1s).has_value());
    // One of the two goes: the other end is over, and what came over it is gone.
    b.ends();
    expect(eventually([&] { return over == 2; }));
    expect(!asks->call("host/b/service/open", {}, 1s).has_value());
    expect(asks->ping().has_value());
}};

UTest Carry__OneThatIsSlowHoldsUpNobody{"Carry.OneThatIsSlowHoldsUpNobody", clause{"XBUS-CARRY"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    Bus  a{"a"};
    Wire wire;
    std::atomic<bool> over{false};
    std::jthread on_a{[&] { carry(*a.router, wire.end(false), Permissions::all()), over = true; }};
    // Somebody who subscribes to everything and reads nothing.
    const auto far   = wire.end(true);
    const auto frame = [](openbus::Kind kind, std::uint32_t channel, std::string payload) {
        return openbus::encode({.kind = static_cast<std::uint8_t>(kind), .codec = static_cast<std::uint16_t>(openbus::Codec::fields), .channel = channel, .payload = std::move(payload)});
    };
    expect(far.write(frame(openbus::Kind::hello, 0, openbus::Fields{{"node", "far"}, {"name", "far"}}.encode()) + frame(openbus::Kind::subscribe, 1, openbus::address(openbus::Fields{{"pattern", "topic/**"}}, {}))));
    auto one = a.node("one"), other = a.node("other");
    std::atomic<int> heard{0};
    other->subscribe("topic/**", [&](const Message&) { ++heard; });
    expect(static_cast<bool>(other->ping()));
    const std::string large(500'000, 'x');
    int said = 0;
    for (; said < 400 && !over; ++said) {
        expect(fatal(one->publish("topic/x", large)));
        expect(fatal(eventually([&] { return heard > said; }))) << said;
    }
    expect(over.load()) << "it was ended, for it took nothing";
    expect(one->ping().has_value() && eq(heard.load(), said));
}};

// Whoever feeds a pipe may outlive the router that reads it.
UTest Carry__AnEndOutlivesItsRouter{"Carry.AnEndOutlivesItsRouter", clause{"XBUS-CARRY"}, [] {
    if constexpr (native_windows) skip("the Windows backend's local sockets are checked by the programs that use them");
    for (int round = 0; round < 20; ++round) {
        Bus  a{"a"};
        std::atomic<bool> closed{false}, enough{false};
        const auto end = a.router->adopt({.send = [](std::string_view) { return true; }, .close = [&] { closed = true; }}, Permissions::all());
        std::jthread feeds{[&] {
            while (!enough) end->feed(openbus::encode({.kind = static_cast<std::uint8_t>(openbus::Kind::ping), .channel = 1}));
        }};
        std::this_thread::sleep_for(3ms);
        a.ends();
        expect(closed.load()) << "whoever carries it is told";
        std::this_thread::sleep_for(3ms);
        enough = true;
        feeds.join();
        expect(!end->has_room(0ms));
        end->feed("x"), end->closed();
    }
}};
