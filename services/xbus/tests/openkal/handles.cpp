// XBus over openkal, what an image's backend alone has (the manifest builds this program for the image
// targets): a directory beside a call arrives as a directory and an answer brings one back; a program whose
// backend is of descriptors reaches the same router by bytes; what a router that ended left at its name is
// nobody's.
import std;
import openbus.conformance;
import openkal.fs;
import openkal.macros;
import openkal.types;
import luban.xbus.router;
import luban.xbus.node;
import luban.xbus.raw;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace m = kal::macros;
using luban::xbus::Address;
using luban::xbus::Handle;

namespace {

struct Home {
    fs::path root;
    explicit Home(std::string_view name) {
        root = fs::temp_directory_path() / std::format("{}-{:x}", name, std::random_device{}());
        fs::create_directories(root);
    }
    ~Home() { std::error_code ec; fs::remove_all(root, ec); }
};

struct Running {
    luban::xbus::Router router;
    std::atomic<bool> stop { false };
    std::jthread thread;
    explicit Running(std::vector<Address> at) : router({.root = "host/test", .listen = std::move(at)}) {
        if (auto l = router.listen(); !l) throw std::runtime_error(l.error());
        thread = std::jthread([this] { router.run(stop); });
    }
    ~Running() { stop = true; }
};

std::shared_ptr<luban::xbus::Node> node(const Address& at, std::string name) {
    auto n = luban::xbus::Node::connect({.name = std::move(name), .router = at});
    if (!n) throw std::runtime_error(n.error());
    return *n;
}

// A directory by its path: beneath the one this program holds whose name is the longest that holds it.
Handle directory(const fs::path& path) {
    const auto text = path.generic_string();
    std::array<char, 4096> name {};
    kal_dir base {}, out {};
    std::size_t longest = 0;
    for (kal_uintptr i = 0; i < kal_fs_preopen_count(); ++i) {
        kal_dir d {};
        kal_uintptr n = 0;
        if (kal_fs_preopen(i, &d, name.data(), name.size(), &n) != kal_ok || n == 0 || n > name.size()) continue;
        std::ranges::replace(std::span{name}.first(n), '\\', '/');
        std::string_view top {name.data(), n};
        while (top.ends_with('/')) top.remove_suffix(1);
        if (!text.starts_with(top) || (base.h && top.size() < longest)) continue;
        base = d;
        longest = top.size();
    }
    const auto rest = text.substr(std::min(longest + 1, text.size()));
    if (!base.h || kal_fs_open_dir(base, rest.data(), rest.size(), &out) != kal_ok) throw std::runtime_error("no directory " + text);
    return Handle(static_cast<std::intptr_t>(out.h), m::KAL_KIND_DIR_M);
}

Handle file(const Handle& in, std::string_view name) {
    kal_file f {};
    if (kal_fs_open(kal_dir{static_cast<std::uintptr_t>(in.value())}, name.data(), name.size(), m::KAL_OPEN_READ_M, &f) != kal_ok)
        throw std::runtime_error("no file " + std::string(name));
    return Handle(static_cast<std::intptr_t>(f.h), m::KAL_KIND_FILE_M);
}

std::string content(const Handle& f) {
    std::array<char, 256> bytes {};
    const auto n = kal_fs_read_at(kal_file{static_cast<std::uintptr_t>(f.value())}, bytes.data(), bytes.size(), 0);
    return n < 0 ? std::format("openkal {}", n) : std::string(bytes.data(), static_cast<std::size_t>(n));
}

void write_file(const fs::path& at, std::string_view text) { std::ofstream(at, std::ios::binary) << text; }

struct Raw final : openbus::conformance::Connection {
    std::unique_ptr<luban::xbus::RawConnection> c;
    bool send(std::string_view b) override { return c->send(b); }
    std::optional<std::string> receive(std::chrono::milliseconds w) override { return c->receive(w); }
};

}  // namespace

UTest Xbus__HandlesArriveAsWhatTheyAre{"Xbus.HandlesArriveAsWhatTheyAre", tag{"area:luban"}, clause{"XBUS-HANDLES"}, [] {
    const Home home{"xbus-kinds"};
    for (const char* d : {"project", "answers"}) fs::create_directory(home.root / d);
    write_file(home.root / "project" / "note", "inside the directory");
    write_file(home.root / "plain", "a file");
    write_file(home.root / "answers" / "note", "the answer's");
    const Address at{"local", (home.root / "bus").string()};
    Running r({at});
    auto server = node(at, "server"), client = node(at, "client");

    // A frame larger than one of the connection's messages: its handles are still its own.
    std::vector<std::uintptr_t> kinds;
    std::vector<std::string> read;
    std::size_t length = 0;
    expect(fatal(static_cast<bool>(server->offer("service/start", {}, [&](luban::xbus::Call c) {
        length = c.body().size();
        for (const auto& h : c.take_handles()) {
            kinds.push_back(h.kind());
            read.push_back(h.kind() == m::KAL_KIND_DIR_M ? content(file(h, "note")) : content(h));
        }
        std::vector<Handle> back;
        back.push_back(directory(home.root / "answers"));
        c.reply_with("started", std::move(back));
        c.end();
    }))));
    std::vector<Handle> with;
    with.push_back(directory(home.root / "project"));
    with.push_back(file(directory(home.root), "plain"));
    with.push_back(directory(home.root / "answers"));
    auto said = client->call_with("service/start", std::string(300'000, 'b'), std::move(with));
    expect(fatal(static_cast<bool>(said)));
    expect(eq(length, 300'000u));
    expect(eq(kinds, (std::vector<std::uintptr_t>{m::KAL_KIND_DIR_M, m::KAL_KIND_FILE_M, m::KAL_KIND_DIR_M})));
    expect(eq(read, (std::vector<std::string>{"inside the directory", "a file", "the answer's"})));
    expect(fatal(eq(said->size(), 1u)));
    expect(eq(said->front().body, "started"));
    expect(fatal(eq(said->front().handles.size(), 1u)));
    expect(eq(content(file(said->front().handles.front(), "note")), "the answer's"));
}};

// By bytes, as a program with a backend of descriptors comes: everything but what only a message carries.
UTest Xbus__AProgramOfDescriptorsReachesTheSameRouter{"Xbus.AProgramOfDescriptorsReachesTheSameRouter", tag{"area:luban"}, clause{"XBUS-HANDLES"}, clause{"OPENBUS-CONFORMANCE"}, [] {
    const Home home{"xbus-bytes"};
    fs::create_directory(home.root / "project");
    const Address messages{"local", (home.root / "bus").string()}, bytes{"unix", (home.root / "sock").string()};
    Running r({messages, bytes});
    const auto report = openbus::conformance::check([&]() -> std::unique_ptr<openbus::conformance::Connection> {
        auto c = luban::xbus::RawConnection::connect(bytes);
        if (!c) return nullptr;
        auto raw = std::make_unique<Raw>();
        raw->c = std::move(*c);
        return raw;
    });
    for (const auto& f : report.failed) expect(false) << f;
    expect(gt(report.held, 25));

    auto here = node(messages, "here"), there = node(bytes, "there");
    std::atomic<int> brought { -1 };
    const auto counts = [&](luban::xbus::Call c) { brought = static_cast<int>(c.take_handles().size()); c.reply("done"); c.end(); };
    expect(static_cast<bool>(here->offer("service/here", {}, counts)));
    expect(static_cast<bool>(there->offer("service/there", {}, counts)));
    const auto project = [&] { std::vector<Handle> h; h.push_back(directory(home.root / "project")); return h; };
    const auto refused = there->call_with("service/here", "", project());
    expect(fatal(!static_cast<bool>(refused))) << "its own way carries no directory, and it is told";
    expect(eq(brought.load(), -1)) << "nothing was asked for";
    expect(static_cast<bool>(here->call_with("service/there", "", project())));
    expect(eq(brought.load(), 0)) << "the way out carries none: the call arrives without it";
    expect(static_cast<bool>(here->call("service/there")));
}};

UTest Xbus__WhatARouterLeftAtItsNameIsNobodys{"Xbus.WhatARouterLeftAtItsNameIsNobodys", tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    const Home home{"xbus-left"};
    write_file(home.root / "bus", "");
    write_file(home.root / "bus.lock", "");
    const Address at{"local", (home.root / "bus").string()};
    Running r({at});
    expect(static_cast<bool>(node(at, "client")->ping()));
}};
