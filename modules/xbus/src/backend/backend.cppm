// xbus.detail.backend: everything XBus asks of the operating system, and
// nothing above it sees how. The primitives are what the openbus transports
// need: a local channel at an address that carries handles, one thread
// waiting for many, shared memory, a clock, a program started on its own.
// Backends, one per target: POSIX (backend/posix.cpp), Windows
// (backend/windows.cpp), and openkal (backend/openkal.cpp), which is an
// image's on every system. Only XBus imports this module.
export module luban.xbus.detail.backend;

import std;

export namespace luban::xbus::detail::backend {

// An object of the operating system this side owns, released when dropped: a
// connection, a listener, or what travels beside a frame (memory both sides
// map, a directory). `kind` is what it is where the system keeps kinds apart
// (openkal's, KAL_KIND_*), else 0.
class Handle {
public:
    Handle() = default;
    explicit Handle(std::intptr_t v, std::uintptr_t kind = 0) : v_(v), kind_(kind) {}
    // One that stays its owner's, who keeps it open until whoever it is sent to has it: for a call, until
    // the answer.
    static Handle lent(std::intptr_t v, std::uintptr_t kind = 0) {
        Handle h(v, kind);
        h.lent_ = true;
        return h;
    }
    // One that is a part of another object, as a connection's stream is: it travels as itself, and what is
    // released in the end is `whole`.
    static Handle part_of(Handle whole, std::intptr_t v, std::uintptr_t kind = 0) {
        Handle h = lent(v, kind);
        h.whole_ = std::make_unique<Handle>(std::move(whole));
        return h;
    }
    Handle(Handle&& o) noexcept : v_(std::exchange(o.v_, -1)), kind_(o.kind_), lent_(o.lent_), whole_(std::move(o.whole_)) {}
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) { reset(); v_ = std::exchange(o.v_, -1); kind_ = o.kind_; lent_ = o.lent_; whole_ = std::move(o.whole_); }
        return *this;
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    bool valid() const { return v_ != -1; }
    std::intptr_t value() const { return v_; }
    std::uintptr_t kind() const { return kind_; }
    std::intptr_t release() {
        if (whole_) static_cast<void>(whole_->release());
        return std::exchange(v_, -1);
    }
    void reset() {
        if (valid() && !lent_) close();
        v_ = -1;
        lent_ = false;
        whole_.reset();
    }
private:
    void close();    // the backend's
    std::intptr_t v_ { -1 };
    std::uintptr_t kind_ { 0 };
    bool lent_ { false };
    std::unique_ptr<Handle> whole_;
};

// A local channel's place, from an address's scheme and where (xbus.address):
// its listeners, one for each way the backend offers there. A place nothing
// answers at yet (a live router there is refused, never replaced); `shared`:
// every user of this machine may connect (a system's router -- who may do
// what is the router's to decide), else its owner only.
std::expected<std::vector<Handle>, std::string> listen(std::string_view scheme, std::string_view where, bool shared = false);
std::expected<Handle, std::string> connect(std::string_view scheme, std::string_view where);
Handle accept(const Handle& listener);
// What a scheme's location is here (for a log, for removing it when done).
std::string location(std::string_view scheme, std::string_view where);
void forget(std::string_view scheme, std::string_view where);

struct Received {
    std::size_t bytes { 0 };
    std::vector<Handle> handles;
    bool would_block { false };
};
// nullopt on an error; bytes == 0 without would_block at the end.
std::optional<Received> read(const Handle& h, std::span<char> buf);
// Whether `h` travels over this connection and arrives as what it is; of no handle, whether memory does.
bool carries(const Handle& connection, const Handle& h);
// Bytes taken; -1 on an error, 0 when full. The handles go with the first of
// them, and are no longer the caller's then.
long write(const Handle& h, std::string_view bytes, std::span<Handle> handles = {});

struct Ready {
    const Handle* handle { nullptr };
    bool want_write { false };
    bool readable { false }, writable { false }, closed { false };
};

// What one thread waits for: its listeners, its connections, and a word from
// another thread. It is declared before what it waits for, which it outlives;
// what was written to a connection already released leaves before it ends, or
// after a moment.
class Loop {
public:
    Loop();
    ~Loop();
    Loop(const Loop&) = delete;
    Loop& operator=(const Loop&) = delete;
    void wait(std::span<Ready> set, int timeout_ms);
    void wake();      // from any thread
    struct State;
private:
    std::unique_ptr<State> s_;
};

// What the other side of a local channel is, said as text ("uid 1000, pid
// 42"); empty when the platform does not say.
std::string identity(const Handle& h);

// Memory: its handle is given away to whom is to map it as well; the mapping stays.
struct Shared {
    Handle handle;
    std::byte* data { nullptr };
    std::size_t size { 0 };
};
std::optional<Shared> create_shared(std::string_view name, std::size_t size);
std::optional<Shared> map_shared(Handle h, std::size_t size);
void unmap(Shared& s);

std::uint64_t now_ns();
std::string host_name();
std::optional<std::string> environment(std::string_view name);
bool spawn_detached(const std::vector<std::string>& argv);

}  // namespace luban::xbus::detail::backend

// What Linux and macOS answer apart, for the POSIX backend (posix_linux.cpp, posix_macos.cpp).
namespace luban::xbus::detail::backend::sys {
void no_sigpipe(int fd);
bool short_name(const std::filesystem::path& path, std::string& name, int& dirfd);
int send_flags();
std::string peer(int fd);
int anonymous_file(std::string_view name);
bool memory_travels();   // whether a socket passes such a file on
}  // namespace luban::xbus::detail::backend::sys
