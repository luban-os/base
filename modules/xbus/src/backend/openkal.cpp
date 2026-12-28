// xbus.detail.backend over openkal: an image's, on every system (the manifest
// selects this unit for the image targets).
//
// A LOCAL CHANNEL IS A CONNECTION OF MESSAGES. Its boundaries are not used --
// frames are cut from the bytes as anywhere -- but its handles arrive as what
// they are: a directory as a directory, a unit of programs as a unit. A
// router's name is listened at a second time as a stream of bytes, which is
// what a program with a backend of descriptors connects to; over that one
// only memory travels.
//
// ONE THREAD WAITS FOR ALL OF THEM through openkal's queue. A receive is
// submitted while what the last one brought has been read, an accept while no
// connection waits to be taken, a send when something is written and the last
// has left. A peer that reads nothing keeps its own bytes waiting, nobody's
// else.
//
// WHAT THE SYSTEM HOLDS OUTLIVES THE HANDLE. A buffer is the system's until
// its operation completes, so a connection released with one outstanding is
// kept by its loop until the completion has come back, and one released with
// something still to send first sends it, for a moment at most.
//
// ONE ROUTER HAS A NAME, by a lock on a file beside it, which the system lets
// go of when the program ends however it ends: what a router that ended left
// at the name is then nobody's, and is removed.
module luban.xbus.detail.backend;

import std;
import openkal.types;
import openkal.macros;
import openkal.fs;
import openkal.stream;
import openkal.conn;
import openkal.event;
import openkal.process;
import openkal.env;
import openkal.map;

// Resolved by a loader that has it (openkal 0.27.6). Without it a connection is waited for as long as the system does.
extern "C" [[gnu::weak]] int kal_timeout_conn_open(kal_uintptr shape, const struct kal_place* at, kal_u64 timeout_ns, struct kal_conn* out);

namespace luban::xbus::detail::backend {

namespace {

namespace fs = std::filesystem;
namespace m = kal::macros;

constexpr std::uintptr_t kSource = ~std::uintptr_t{0};   // a Handle that is a connection or a listener of this unit
constexpr std::uintptr_t kMessages = m::KAL_CONN_MESSAGE_M | m::KAL_CONN_HANDLES_M;
constexpr std::size_t kPiece = 65536;                    // what is received, and sent, at a time
constexpr std::size_t kBrought = 64;                     // the most handles one of openkal's messages brings
constexpr auto kLinger = std::chrono::milliseconds(200);
constexpr int kGone = 128;                               // so many that came and went, one after the other, before the listener rests
constexpr auto kTaken = std::chrono::seconds(2);         // how long a connection waits where so many wait already that none is let in

bool passes_memory() { return kal::conn::has(kal::conn::stream_handles); }

// ── names ────────────────────────────────────────────────────────────

struct Names {
    std::optional<fs::path> messages, bytes;
};

bool absolute(std::string_view where) {
    return where.starts_with('/') || (where.size() > 2 && where[1] == ':' && (where[2] == '/' || where[2] == '\\'));
}

fs::path runtime() {
    if (const char* r = std::getenv("XDG_RUNTIME_DIR"); r && *r) return r;
    std::error_code ec;
    return fs::temp_directory_path(ec) / "xbus-1000";
}

// local:<name> under the runtime place, local:/<path> there; unix:<path> exactly, a stream as every
// program's socket is.
std::optional<Names> names(std::string_view scheme, std::string_view where) {
    if (scheme == "unix") return Names{.bytes = fs::path(where)};
    if (scheme != "local") return std::nullopt;
    if (absolute(where)) return Names{.messages = fs::path(where)};
    const auto at = runtime() / "openbus" / std::string(where);
    return Names{.messages = fs::path(at) += ".bus", .bytes = fs::path(at) += ".sock"};
}

// A name as openkal has it: the directory it is in, and itself.
struct Place {
    kal_dir dir {};
    std::string name;
    Place() = default;
    Place(Place&& o) noexcept : dir(std::exchange(o.dir, {})), name(std::move(o.name)) {}
    Place(const Place&) = delete;
    Place& operator=(const Place&) = delete;
    ~Place() { if (dir.h) kal::fs::close(dir); }
    kal_place at() const { return {sizeof(kal_place), dir, name.data(), name.size(), nullptr}; }
};

// Among what this program holds. The names of some systems come with the other separator.
std::optional<Place> place(const fs::path& path) {
    auto text = path.string();
    if (text.size() > 1 && text[1] == ':') std::ranges::replace(text, '\\', '/');
    const auto cut = text.rfind('/');
    if (cut == std::string::npos || cut + 1 == text.size()) return std::nullopt;
    const auto in = std::string_view(text).substr(0, cut + 1);
    const auto at = kal::fs::locate(in.data(), in.size());
    const auto rest = at.rest == in.size() ? std::string_view{"."} : in.substr(at.rest, cut - at.rest);
    Place p;
    if (at.base.h == 0 || kal_fs_open_dir(at.base, rest.data(), rest.size(), &p.dir) != kal_ok) return std::nullopt;
    p.name = text.substr(cut + 1);
    return p;
}

}  // namespace

// ── a connection or a listener ───────────────────────────────────────

struct Source {
    enum class What : std::uint8_t { listener, connection };
    What what { What::connection };
    bool messages { true };
    std::uintptr_t word { 0 };
    kal_file lock {};                        // a listener's: its name is this program's while it holds
    Loop::State* loop { nullptr };
    int outstanding { 0 };                   // operations not handed back
    bool released { false }, failed { false }, ended { false };
    bool receiving { false }, sending { false };
    // What came and was not read yet; the connections not taken yet. Of its room nothing is written that did not come: a
    // connection that says little costs a page, and there may be thousands.
    std::unique_ptr<char[]> in;
    std::size_t in_size { 0 }, in_at { 0 };
    kal_message room {};
    std::array<kal_handle, kBrought> brought {};
    std::vector<Handle> handles;
    std::deque<std::uintptr_t> accepted;
    int gone { 0 };                          // the last ones to come were gone before they were taken
    // What was written and has not left; what is leaving.
    std::string out, leaving;
    std::vector<Handle> out_handles, leaving_handles;
    std::vector<kal_handle> carried;
    kal_message message {};
    std::size_t left { 0 };

    bool readable() const { return in_at < in_size || !accepted.empty() || ended; }
    bool has_room() const { return out.size() < kPiece; }
    bool unsent() const { return !failed && (sending || !out.empty()); }
    std::uintptr_t kind() const { return what == What::listener ? m::KAL_KIND_LISTENER_M : m::KAL_KIND_CONN_M; }
    void close() {
        if (word) kal_close({kind(), std::exchange(word, 0)});
        if (lock.h) kal::fs::close(std::exchange(lock, {}));
    }
};

struct Loop::State {
    kal_event queue {};
    std::set<Source*> kept;                  // released, an operation still outstanding
    std::vector<std::pair<Source*, std::chrono::steady_clock::time_point>> lingering;

    // An operation is told by its source and which of the source's two it is.
    static kal_u64 tag(Source& s, bool send) { return reinterpret_cast<std::uintptr_t>(&s) | (send ? 1u : 0u); }

    void submit(Source& s, int e, bool& submitted) {
        if (e == kal_err_again) return;          // at the next round
        if (e != kal_ok) { s.failed = s.ended = true; return; }
        submitted = true;
        ++s.outstanding;
    }

    void receive(Source& s) {
        if (s.receiving || s.readable() || s.failed || s.released) return;
        if (s.what == Source::What::listener) {
            submit(s, kal_event_accept(queue, kal_listener{s.word}, tag(s, false)), s.receiving);
            return;
        }
        if (!s.in) s.in = std::make_unique_for_overwrite<char[]>(kPiece);
        s.room = {sizeof(kal_message), s.in.get(), kPiece, s.brought.data(), s.messages || passes_memory() ? s.brought.size() : 0};
        submit(s, kal_event_recv(queue, kal_conn{s.word}, &s.room, tag(s, false)), s.receiving);
    }

    // One of the handles names nothing any more, as a unit does whose programs have ended and whose group the system has removed, and goes
    // nowhere. What is said beside them goes without: the other side is given none, as over a way that carries none. False: none is left to
    // blame, and it is the connection.
    static bool without_handles(Source& s) {
        if (s.left != 0 || s.carried.empty()) return false;
        s.carried.clear();
        s.leaving_handles.clear();
        return true;
    }

    void send(Source& s) {
        if (s.sending || s.failed || s.what == Source::What::listener) return;
        if (s.left == s.leaving.size()) {
            if (s.out.empty()) return;
            s.leaving = std::exchange(s.out, {});
            s.leaving_handles = std::exchange(s.out_handles, {});
            s.carried.clear();
            for (const auto& h : s.leaving_handles) s.carried.push_back({h.kind(), static_cast<std::uintptr_t>(h.value())});
            s.left = 0;
        }
        int e = kal_ok;
        do {
            const bool first = s.left == 0;
            s.message = {sizeof(kal_message), s.leaving.data() + s.left, s.leaving.size() - s.left, first ? s.carried.data() : nullptr,
                         first ? s.carried.size() : 0};
            e = kal_event_send(queue, kal_conn{s.word}, &s.message, tag(s, true));
        } while (e != kal_ok && e != kal_err_again && without_handles(s));
        submit(s, e, s.sending);
    }

    void completed(const kal_completion& c) {
        if (c.tag == 0) return;                  // a word from another thread
        auto& s = *reinterpret_cast<Source*>(static_cast<std::uintptr_t>(c.tag & ~kal_u64{1}));
        --s.outstanding;
        if (c.tag & 1) {
            s.sending = false;
            if (c.result < 0) s.failed = !without_handles(s);
            else s.left += static_cast<std::size_t>(c.result);
            if (s.left == s.leaving.size() || s.failed) s.leaving_handles.clear();
            if (!s.released) send(s);
        } else {
            s.receiving = false;
            if (s.what == Source::What::listener) {
                // Only a want of room is the listener's own, and lasts. Anything else was one connection's, and it has gone.
                if (c.result == 0 && c.word) { s.accepted.push_back(c.word); s.gone = 0; }
                else if (c.result == -kal_err_no_memory || (c.result != -kal_err_closed && ++s.gone >= kGone)) { s.failed = s.ended = true; s.gone = 0; }
            } else if (c.result <= 0) {
                s.ended = true;
                s.failed = s.failed || (c.result < 0 && c.result != -kal_err_closed);
            } else {
                s.in_at = 0;
                s.in_size = static_cast<std::size_t>(c.result);
                for (kal_uintptr i = 0; i < c.count; ++i) s.handles.emplace_back(static_cast<std::intptr_t>(s.brought[i].h), s.brought[i].kind);
            }
        }
        if (s.released && s.outstanding == 0) { kept.erase(&s); delete &s; }
    }

    void take(std::chrono::milliseconds most) {
        std::array<kal_completion, 32> done;
        for (;;) {
            done.fill(kal::event::blank());
            const auto bound = most.count() < 0 ? kal::event::forever : static_cast<kal_u64>(most.count()) * 1'000'000u;
            const auto n = kal_event_wait(queue, done.data(), done.size(), bound);
            for (kal_intptr i = 0; i < n; ++i) completed(done[static_cast<std::size_t>(i)]);
            if (n < static_cast<kal_intptr>(done.size())) return;
            most = std::chrono::milliseconds(0);
        }
    }

    // Released: at once, or when what it had to send has left.
    void let_go(Source* s) {
        if (s->what == Source::What::connection && s->unsent()) {
            lingering.emplace_back(s, std::chrono::steady_clock::now() + kLinger);
            return;
        }
        finish(s);
    }
    void finish(Source* s) {
        s->released = true;
        s->close();
        if (s->outstanding == 0) delete s;
        else kept.insert(s);
    }
    void leave() {
        const auto now = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < lingering.size();) {
            auto [s, until] = lingering[i];
            send(*s);
            if (s->unsent() && now < until) { ++i; continue; }
            lingering.erase(lingering.begin() + static_cast<std::ptrdiff_t>(i));
            finish(s);
        }
    }
};

namespace {

Source* source(const Handle& h) { return h.valid() && h.kind() == kSource ? reinterpret_cast<Source*>(h.value()) : nullptr; }
Handle owned(std::unique_ptr<Source> s) { return Handle(reinterpret_cast<std::intptr_t>(s.release()), kSource); }

Handle connection(std::uintptr_t word, bool messages) {
    auto s = std::make_unique<Source>();
    s->messages = messages;
    s->word = word;
    return owned(std::move(s));
}

std::expected<Handle, int> reach(const fs::path& path, bool messages) {
    const auto p = place(path);
    if (!p) return std::unexpected(int{kal_err_not_found});
    const auto at = p->at();
    const auto shape = messages ? kMessages : passes_memory() ? m::KAL_CONN_HANDLES_M : 0;
    kal_conn c {};
    const int e = kal_timeout_conn_open ? kal_timeout_conn_open(shape, &at, std::chrono::nanoseconds(kTaken).count(), &c) : kal_conn_open(shape, &at, &c);
    if (e != kal_ok) return std::unexpected(e);
    return connection(c.h, messages);
}

}  // namespace

void Handle::close() {
    if (auto* s = source(*this)) {
        if (s->loop) s->loop->let_go(s);
        else { s->close(); delete s; }
    } else {
        kal_close({kind_, static_cast<std::uintptr_t>(v_)});
    }
}

Loop::Loop() : s_(std::make_unique<State>()) { (void)kal_event_open(&s_->queue); }

// The queue's release gives every buffer back (openkal 7.24), so what was kept for one goes after it.
Loop::~Loop() {
    for (s_->leave(); !s_->lingering.empty(); s_->leave()) s_->take(std::chrono::milliseconds(10));
    if (s_->queue.h) kal::event::close(s_->queue);
    for (auto* s : s_->kept) delete s;
}

void Loop::wake() { (void)kal_event_post(s_->queue, 0); }

void Loop::wait(std::span<Ready> set, int timeout_ms) {
    s_->leave();
    bool now = false;
    for (auto& r : set) {
        auto* s = r.handle ? source(*r.handle) : nullptr;
        if (!s) continue;
        s->loop = s_.get();
        s_->send(*s);
        s_->receive(*s);
        now = now || s->readable() || s->failed || (r.want_write && s->has_room());
    }
    // What lingers is looked at again when its moment is over, however long the caller would wait.
    auto most = std::chrono::milliseconds(now ? 0 : timeout_ms);
    if (!s_->lingering.empty() && (most.count() < 0 || most > kLinger)) most = kLinger;
    s_->take(most);
    for (auto& r : set) {
        const auto* s = r.handle ? source(*r.handle) : nullptr;
        r.readable = s && s->readable();
        r.writable = s && s->has_room();
        r.closed = s && (s->failed || s->ended);
    }
}

std::expected<Handle, std::string> connect(std::string_view scheme, std::string_view where) {
    const auto at = names(scheme, where);
    if (!at) return std::unexpected(std::format("this backend has no {}: addresses", scheme));
    const auto nobody_taken = [&] { return std::unexpected(std::format("what is at {} takes no connection", location(scheme, where))); };
    if (at->messages) {
        auto h = reach(*at->messages, true);
        if (h) return std::move(*h);
        if (h.error() == kal_err_again) return nobody_taken();
    }
    // A router with a backend of descriptors is at a stream.
    auto h = reach(at->bytes.value_or(at->messages.value_or(fs::path{})), false);
    if (h) return std::move(*h);
    if (h.error() == kal_err_again) return nobody_taken();
    return std::unexpected(std::format("nothing answers at {}", location(scheme, where)));
}

std::expected<std::vector<Handle>, std::string> listen(std::string_view scheme, std::string_view where, bool shared) {
    const auto at = names(scheme, where);
    if (!at) return std::unexpected(std::format("this backend has no {}: addresses", scheme));
    if (shared) return std::unexpected("here a name is its owner's: who else may connect cannot be said");
    const auto first = at->messages ? *at->messages : *at->bytes;
    std::error_code ec;
    fs::create_directories(first.parent_path(), ec);
    auto beside = place(fs::path(first) += ".lock");
    if (!beside) return std::unexpected(std::format("{} cannot be reached", first.parent_path().string()));
    kal_file lock {};
    int held = kal_fs_open(beside->dir, beside->name.data(), beside->name.size(), m::KAL_OPEN_READ_M | m::KAL_OPEN_WRITE_M | m::KAL_OPEN_CREATE_M, &lock);
    if (held == kal_ok && (held = kal_fs_lock(lock, 0, 0, m::KAL_LOCK_EXCLUSIVE_M)) != kal_ok) kal::fs::close(std::exchange(lock, {}));
    // A router with a backend of descriptors holds no lock; it answers.
    if (held == kal_err_again || (at->bytes && reach(*at->bytes, false)) || (held != kal_ok && at->messages && reach(*at->messages, true)))
        return std::unexpected(std::format("a router already answers at {}", first.string()));
    // Where nothing comes of it, whoever tries again finds nobody.
    const std::unique_ptr<kal_file, void (*)(kal_file*)> held_until {&lock, [](kal_file* one) { if (one->h) kal::fs::close(*one); }};
    std::vector<Handle> out;
    for (const auto& [path, messages] : {std::pair{at->messages, true}, std::pair{at->bytes, false}}) {
        if (!path) continue;
        const auto p = place(*path);
        if (!p) return std::unexpected(std::format("{} cannot be reached", path->parent_path().string()));
        (void)kal_fs_remove(p->dir, p->name.data(), p->name.size());
        const auto here = p->at();
        kal_listener l {};
        if (const int e = kal_conn_listen(messages ? kMessages : passes_memory() ? m::KAL_CONN_HANDLES_M : 0, &here, &l); e != kal_ok)
            return std::unexpected(e == kal_err_not_supported ? std::format("cannot listen at {}: a file system like that one holds no sockets", path->string())
                                                              : std::format("cannot listen at {} (openkal {})", path->string(), e));
        auto s = std::make_unique<Source>();
        s->what = Source::What::listener;
        s->messages = messages;
        s->word = l.h;
        s->lock = std::exchange(lock, {});
        out.push_back(owned(std::move(s)));
    }
    return out;
}

Handle accept(const Handle& listener) {
    auto* s = source(listener);
    if (!s) return {};
    if (s->accepted.empty()) {
        s->failed = s->ended = false;            // one refused is asked for again when the caller comes back
        return {};
    }
    const auto word = s->accepted.front();
    s->accepted.pop_front();
    return connection(word, s->messages);
}

std::string location(std::string_view scheme, std::string_view where) {
    const auto at = names(scheme, where);
    return !at ? std::string(where) : (at->messages ? *at->messages : *at->bytes).string();
}

void forget(std::string_view scheme, std::string_view where) {
    const auto at = names(scheme, where);
    if (!at) return;
    for (const auto& path : {at->messages, at->bytes})
        if (path)
            if (const auto p = place(*path)) (void)kal_fs_remove(p->dir, p->name.data(), p->name.size());
}

std::optional<Received> read(const Handle& h, std::span<char> buf) {
    auto* s = source(h);
    if (!s) return std::nullopt;
    if (s->in_at < s->in_size) {
        Received r{.bytes = std::min(buf.size(), s->in_size - s->in_at), .handles = std::exchange(s->handles, {})};
        std::memcpy(buf.data(), s->in.get() + s->in_at, r.bytes);
        s->in_at += r.bytes;
        return r;
    }
    if (s->failed) return std::nullopt;
    return Received{.would_block = !s->ended};
}

bool carries(const Handle& connection, const Handle& h) {
    const auto* s = source(connection);
    return s && (s->messages || ((!h.valid() || h.kind() == m::KAL_KIND_FILE_M) && passes_memory()));
}

long write(const Handle& h, std::string_view bytes, std::span<Handle> handles) {
    auto* s = source(h);
    if (!s || s->failed) return -1;
    if (!s->has_room() || s->out_handles.size() + handles.size() > kBrought) return 0;
    const auto n = std::min(bytes.size(), kPiece - s->out.size());
    s->out.append(bytes.substr(0, n));
    s->out_handles.append_range(handles | std::views::as_rvalue);
    return static_cast<long>(n);
}

// openkal names no user and no program on the other side: who may connect is who reaches the name.
std::string identity(const Handle&) { return {}; }

std::optional<Shared> create_shared(std::string_view, std::size_t size) {
    kal_file f {};
    if (kal_fs_open(kal_dir{}, nullptr, 0, m::KAL_OPEN_READ_M | m::KAL_OPEN_WRITE_M | m::KAL_OPEN_ANONYMOUS_M, &f) != kal_ok) return std::nullopt;
    Handle h(static_cast<std::intptr_t>(f.h), m::KAL_KIND_FILE_M);
    if (kal_fs_truncate(f, size) != kal_ok) return std::nullopt;
    return map_shared(std::move(h), size);
}

std::optional<Shared> map_shared(Handle h, std::size_t size) {
    void* at = nullptr;
    if (h.kind() != m::KAL_KIND_FILE_M
        || kal_map_file(kal_file{static_cast<std::uintptr_t>(h.value())}, 0, size, m::KAL_MAP_WRITE_M | m::KAL_MAP_SHARED_M, &at) != kal_ok)
        return std::nullopt;
    return Shared{std::move(h), static_cast<std::byte*>(at), size};
}

void unmap(Shared& s) {
    if (s.data) kal_map_release(s.data, s.size);
    s.data = nullptr;
    s.handle.reset();
}

std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

// openkal names no machine; a router whose root matters is given it.
std::string host_name() { return "localhost"; }

std::optional<std::string> environment(std::string_view name) {
    const char* v = std::getenv(std::string(name).c_str());
    if (!v || !*v) return std::nullopt;
    return std::string(v);
}

bool spawn_detached(const std::vector<std::string>& argv) {
    if (argv.empty()) return false;
    const auto p = place(argv.front());
    if (!p) return false;
    std::vector<const char*> args, env;
    std::vector<kal_uintptr> arg_sizes, env_sizes;
    for (const auto& a : argv) { args.push_back(a.c_str()); arg_sizes.push_back(a.size()); }
    std::vector<std::string> own;
    std::array<char, 4096> name {};
    for (kal_uintptr i = 0; i < kal_env_var_count(); ++i) {
        const auto n = kal_env_var_at(i, name.data(), name.size());
        if (n <= 0 || static_cast<std::size_t>(n) > name.size()) continue;
        std::string key(name.data(), static_cast<std::size_t>(n));
        if (const char* v = std::getenv(key.c_str())) own.push_back(key + "=" + v);
    }
    for (const auto& e : own) { env.push_back(e.c_str()); env_sizes.push_back(e.size()); }
    kal_spawn how {};
    how.base = how.work = p->dir;
    how.flags = m::KAL_SPAWN_NULL_IN_M | m::KAL_SPAWN_NULL_OUT_M | m::KAL_SPAWN_NULL_ERR_M;
    if (kal::process::has(kal::process::no_terminal)) how.flags |= m::KAL_SPAWN_NO_TERMINAL_M;
    kal_process started {};
    if (kal_process_spawn(&how, p->name.data(), p->name.size(), args.data(), arg_sizes.data(), args.size(), env.data(), env_sizes.data(),
                          env.size(), nullptr, &started) != kal_ok)
        return false;
    kal::process::close(started);
    return true;
}

}  // namespace luban::xbus::detail::backend
