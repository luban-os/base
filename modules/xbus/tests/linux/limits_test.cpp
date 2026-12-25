// XBus at a limit of the system's: with no descriptor left the router rests instead of asking again without
// end, and it takes the connection that waited once there is one.
import std;
import luban.testkit.sys;
import luban.xbus.node;
import luban.xbus.raw;
import luban.xbus.router;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

UTest Xbus__ARouterWithoutADescriptorLeftRests{"Xbus.ARouterWithoutADescriptorLeftRests", tag{"luban"}, tag{"area:luban"}, clause{"XBUS-LISTEN"}, [] {
    const auto root = fs::temp_directory_path() / std::format("xbus-limits-{:x}", std::random_device{}());
    fs::create_directories(root);
    const luban::xbus::Address at{"local", (root / "bus").string()};
    luban::xbus::Router router({.root = "host/test", .listen = {at}});
    expect(fatal(static_cast<bool>(router.listen())));
    auto waiting = luban::xbus::RawConnection::connect(at);
    expect(fatal(static_cast<bool>(waiting)));

    int rounds = 0;
    luban::testkit::sys::posix::without_descriptors([&] {
        for (const auto until = std::chrono::steady_clock::now() + 400ms; std::chrono::steady_clock::now() < until; ++rounds) router.run_once(50);
    });
    expect(le(rounds, 20)) << "400 ms in rounds of at most 50, and one more for each rest";

    std::atomic<bool> stop { false };
    std::jthread serving([&] { router.run(stop); });
    auto node = luban::xbus::Node::connect({.name = "after", .router = at});
    expect(static_cast<bool>(node)) << "the one behind it is answered";
    if (node) expect(static_cast<bool>((*node)->ping()));
    node = std::unexpected("");
    stop = true;
    serving.join();
    std::error_code ec;
    fs::remove_all(root, ec);
}};
