// XBus over openkal, what an image's backend alone has (the manifest builds this program for the image
// targets): a directory beside a call arrives as a directory and an answer brings one back; a program whose
// backend is of descriptors reaches the same router by bytes; what a router that ended left at its name is
// nobody's.
import std;
import openbus.conformance;
import openkal.conn;
import openkal.fs;
import openkal.macros;
import openkal.stream;
import openkal.types;
import luban.xbus.router;
import luban.xbus.node;
import luban.xbus.raw;
import mcpplibs.mtest;

extern "C" [[gnu::weak]] int kal_timeout_conn_open(kal_uintptr shape, const struct kal_place* at, kal_u64 timeout_ns, struct kal_conn* out);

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
    explicit Running(std::vector<Address> at) : router({.root = "host/test", .listen = std::move(at), .permissions = openbus::Permissions::all()}) {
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

Handle directory(const fs::path& path) {
    const auto text = path.string();
    const auto at = kal::fs::locate(text.data(), text.size());
    kal_dir out {};
    if (at.base.h == 0 || kal_fs_open_dir(at.base, text.data() + at.rest, text.size() - at.rest, &out) != kal_ok)
        throw std::runtime_error("no directory " + text);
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

    // One that is lent is sent and stays its owner's.
    const Handle mine = directory(home.root / "project");
    for (int round = 0; round < 2; ++round) {
        read.clear();
        std::vector<Handle> lent;
        lent.push_back(Handle::lent(mine.value(), mine.kind()));
        expect(static_cast<bool>(client->call_with("service/start", "again", std::move(lent))));
        expect(eq(read, (std::vector<std::string>{"inside the directory"})));
    }
    expect(eq(content(file(mine, "note")), "inside the directory"));
}};

// A handle that names nothing goes nowhere, and what is said beside it is heard, over the connection there was. On some systems a
// directory is a file as well, and arrives.
UTest Xbus__AHandleThatIsNothingEndsNoConnection{"Xbus.AHandleThatIsNothingEndsNoConnection", tag{"area:luban"}, clause{"XBUS-HANDLES"}, [] {
    const Home home{"xbus-nothing"};
    const Address at{"local", (home.root / "bus").string()};
    Running r({at});
    auto server = node(at, "server");
    std::atomic<int> welcomes {0};
    auto client = luban::xbus::Node::connect({.name = "client", .router = at, .welcomed = [&] { ++welcomes; }});
    expect(fatal(client.has_value()));
    std::vector<std::string> heard;
    expect(fatal(static_cast<bool>(server->offer("service/hold", {}, [&](luban::xbus::Call c) {
        heard.push_back(std::format("{} {}", c.body(), c.take_handles().size()));
        c.reply("held");
        c.end();
    }))));
    const Handle mine = directory(home.root);
    std::vector<Handle> with;
    with.push_back(Handle::lent(mine.value(), m::KAL_KIND_FILE_M));
    const auto said = (*client)->call_with("service/hold", "one", std::move(with), 5s);
    expect(fatal(said.has_value())) << (said ? "" : said.error().message);
    expect(eq(said->front().body, "held") && heard.size() == 1 && heard.front().starts_with("one "));
    // The next one brings what it has.
    std::vector<Handle> after;
    after.push_back(Handle::lent(mine.value(), mine.kind()));
    expect((*client)->call_with("service/hold", "two", std::move(after), 5s).has_value() && eq(heard.back(), "two 1"));
    expect(eq(welcomes.load(), 1)) << "it was the same connection all along";
}};

// By bytes, as a program with a backend of descriptors comes: everything but what only a message carries.
// An answer brings one end of a connection: it is whoever's it was sent to, and its end there is the end here.
UTest Xbus__AConnectionsStreamComesWithAnAnswer{"Xbus.AConnectionsStreamComesWithAnAnswer", tag{"area:luban"}, clause{"XBUS-HANDLES"}, [] {
    const Home home{"xbus-stream-handle"};
    const Address at{"local", (home.root / "router").string()};
    Running r({at});
    auto server = node(at, "server"), client = node(at, "client");
    std::promise<std::string> heard;
    expect(fatal(server->offer("service/demo/connect", {}, [&](luban::xbus::Call call) {
        kal_conn mine {}, theirs {};
        expect(fatal(eq(kal_conn_pair(0, &mine, &theirs), kal_ok)));
        const auto stream = kal_stream_of({m::KAL_KIND_CONN_M, theirs.h});
        std::vector<Handle> with;
        with.push_back(Handle::part_of(Handle(static_cast<std::intptr_t>(theirs.h), m::KAL_KIND_CONN_M), static_cast<std::intptr_t>(stream.h), m::KAL_KIND_STREAM_M));
        call.reply_with("one end", std::move(with));
        call.end();
        std::thread([mine, &heard] {
            const auto out = kal_stream_of({m::KAL_KIND_CONN_M, mine.h});
            static_cast<void>(kal_stream_write(out, "hello", 5));
            std::string all;
            std::array<char, 64> piece {};
            for (kal_intptr n = 0; (n = kal_stream_read(out, piece.data(), piece.size())) > 0;) all.append(piece.data(), static_cast<std::size_t>(n));
            kal_close({m::KAL_KIND_CONN_M, mine.h});
            heard.set_value(std::move(all));
        }).detach();
    }).has_value()));
    auto said = client->call_with("service/demo/connect", {}, {});
    expect(fatal(said.has_value() && said->size() == 1 && eq(said->front().handles.size(), 1uz)));
    kal_conn link {};
    expect(fatal(eq(kal_conn_adopt(kal_stream{static_cast<std::uintptr_t>(said->front().handles.front().release())}, 0, &link), kal_ok)));
    const auto stream = kal_stream_of({m::KAL_KIND_CONN_M, link.h});
    std::array<char, 64> piece {};
    expect(eq(kal_stream_read(stream, piece.data(), piece.size()), 5) && eq(std::string(piece.data(), 5), "hello"));
    expect(eq(kal_stream_write(stream, "and back", 8), 8));
    kal_close({m::KAL_KIND_CONN_M, link.h});
    auto all = heard.get_future();
    expect(fatal(all.wait_for(5s) == std::future_status::ready)) << "the end does not come: somebody still holds what was sent";
    expect(eq(all.get(), "and back"));
}};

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

UTest Xbus__AStreamClosedAtOnceWasOpenAllTheSame{"Xbus.AStreamClosedAtOnceWasOpenAllTheSame", tag{"area:luban"}, clause{"XBUS-STREAM"}, [] {
    const Home home{"xbus-brief"};
    const Address at{"local", (home.root / "bus").string()};
    Running r({at});
    auto server = node(at, "server"), client = node(at, "client");
    expect(fatal(static_cast<bool>(server->offer_stream("service/brief", {}, [](luban::xbus::Stream st) {
        static_cast<void>(st.write("all of it", 10s));
        st.close();
    }))));
    for (int k = 0; k < 200; ++k) {
        auto st = client->open("service/brief");
        expect(fatal(static_cast<bool>(st.has_value()))) << (st ? std::string{} : st.error().message) << " after " << k;
        std::string got;
        while (const auto chunk = st->read(10s)) got += chunk->bytes;
        expect(fatal(eq(got, std::string{"all of it"}))) << "after " << k;
    }
}};

UTest Xbus__WhatARouterLeftAtItsNameIsNobodys{"Xbus.WhatARouterLeftAtItsNameIsNobodys", tag{"area:luban"}, clause{"XBUS-NAMES"}, [] {
    const Home home{"xbus-left"};
    write_file(home.root / "bus", "");
    write_file(home.root / "bus.lock", "");
    const Address at{"local", (home.root / "bus").string()};
    Running r({at});
    expect(static_cast<bool>(node(at, "client")->ping()));
}};

// A router that stands still lets so many wait and no more: whoever comes after them is told so, and does not wait with them.
UTest Xbus__ARouterThatStandsStillHoldsNobody{"Xbus.ARouterThatStandsStillHoldsNobody", tag{"area:luban"}, clause{"XBUS-LISTEN"}, [] {
    if (!kal_timeout_conn_open) skip("this loader is older than openkal 0.27.6");
    const Home home("xbus-still");
    const Address at{"local", (home.root / "bus").string()};
    luban::xbus::Router router({.root = "host/test", .listen = {at}, .permissions = openbus::Permissions::all()});
    expect(fatal(static_cast<bool>(router.listen())));    // and is never run
    std::vector<std::unique_ptr<luban::xbus::RawConnection>> wait;
    auto began = std::chrono::steady_clock::now();
    for (;; began = std::chrono::steady_clock::now()) {
        auto one = luban::xbus::RawConnection::connect(at);
        if (!one) break;
        wait.push_back(std::move(*one));
        expect(fatal(lt(wait.size(), 5000uz))) << "every one of them is let wait";
    }
    expect(lt(std::chrono::steady_clock::now() - began, 10s));
}};
