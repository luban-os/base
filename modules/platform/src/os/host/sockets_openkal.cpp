// luban.platform:tcp and :local_socket in an image. A loopback TCP connection is mcpplibs.os' net
// (openkal.conn under the loader): what plain HTTP to 127.0.0.1 needs (luban.platform.loopback_http,
// the development fixtures' servers). Listening, local sockets and the multi-socket wait are not
// provided yet -- every such call says so, and the image line (design 2026-12-11 X5c) moves them to
// mcpplibs.os' ipc, which has no multi-socket wait (U3). The manifest selects this unit for the
// openkal targets.
module luban.platform;

import :tcp;
import :local_socket;
import std;
import mcpplibs.os;

namespace luban::platform {

namespace {
constexpr std::string_view kAbsent = "sockets are not available in an image yet";

namespace ipc = mcpplibs::os::ipc;

// A stream's handle is its connection, owned.
ipc::connection* connection_of(std::intptr_t handle) { return reinterpret_cast<ipc::connection*>(handle); }

std::string why(const mcpplibs::os::error& e) { return e.message(); }
}

TcpStream::TcpStream(std::intptr_t handle) : handle_(handle) {}
TcpStream::TcpStream(TcpStream&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}
TcpStream& TcpStream::operator=(TcpStream&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}
TcpStream::~TcpStream() { close(); }
std::expected<TcpStream, std::string> TcpStream::connect_loopback(std::uint16_t port, std::chrono::milliseconds) {
    auto c = mcpplibs::os::net::connect_loopback(port);
    if (!c) return std::unexpected(std::format("127.0.0.1:{}: {}", port, why(c.error())));
    return TcpStream(reinterpret_cast<std::intptr_t>(new ipc::connection(std::move(*c))));
}
std::expected<std::size_t, std::string> TcpStream::receive(std::span<char> bytes, std::chrono::milliseconds timeout) {
    auto got = poll_receive(bytes, timeout);
    if (!got) return std::unexpected(got.error());
    if (!*got) return std::unexpected(std::string("timed out"));
    return **got;
}
std::expected<std::optional<std::size_t>, std::string> TcpStream::poll_receive(std::span<char> bytes,
                                                                               std::chrono::milliseconds timeout) {
    if (handle_ == -1) return std::unexpected(std::string("the connection is closed"));
    auto got = connection_of(handle_)->read_for(timeout, bytes.size());
    if (!got) return std::unexpected(why(got.error()));
    if (!*got) return std::optional<std::size_t>{};
    std::ranges::copy(**got, bytes.begin());
    return std::optional<std::size_t>{(*got)->size()};
}
std::expected<void, std::string> TcpStream::send_all(std::string_view bytes, std::chrono::milliseconds) {
    if (handle_ == -1) return std::unexpected(std::string("the connection is closed"));
    if (auto sent = connection_of(handle_)->write(bytes); !sent) return std::unexpected(why(sent.error()));
    return {};
}
void TcpStream::close() noexcept {
    if (handle_ == -1) return;
    delete connection_of(std::exchange(handle_, -1));
}

LoopbackListener::LoopbackListener(std::intptr_t handle, std::uint16_t port) : handle_(handle), port_(port) {}
LoopbackListener::LoopbackListener(LoopbackListener&& other) noexcept
    : handle_(std::exchange(other.handle_, -1)), port_(std::exchange(other.port_, 0)) {}
LoopbackListener& LoopbackListener::operator=(LoopbackListener&& other) noexcept {
    handle_ = std::exchange(other.handle_, -1);
    port_ = std::exchange(other.port_, 0);
    return *this;
}
LoopbackListener::~LoopbackListener() = default;
std::expected<LoopbackListener, std::string> LoopbackListener::open(std::uint16_t) {
    return std::unexpected(std::string(kAbsent));
}
std::uint16_t LoopbackListener::port() const { return port_; }
std::expected<std::optional<TcpStream>, std::string> LoopbackListener::accept(std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LoopbackListener::close() noexcept { handle_ = -1; }

LocalStream::LocalStream(std::intptr_t handle) : handle_(handle) {}
LocalStream::LocalStream(LocalStream&& other) noexcept : handle_(std::exchange(other.handle_, -1)) {}
LocalStream& LocalStream::operator=(LocalStream&& other) noexcept { handle_ = std::exchange(other.handle_, -1); return *this; }
LocalStream::~LocalStream() = default;
std::expected<LocalStream, std::string> LocalStream::connect(const std::filesystem::path&, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::optional<std::size_t>, std::string> LocalStream::poll_receive(std::span<char>, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<void, std::string> LocalStream::send_all(std::string_view, std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LocalStream::close() noexcept { handle_ = -1; }

LocalListener::LocalListener(std::intptr_t handle, std::filesystem::path path) : handle_(handle), path_(std::move(path)) {}
LocalListener::LocalListener(LocalListener&& other) noexcept
    : handle_(std::exchange(other.handle_, -1)), path_(std::move(other.path_)) {}
LocalListener& LocalListener::operator=(LocalListener&& other) noexcept {
    handle_ = std::exchange(other.handle_, -1);
    path_ = std::move(other.path_);
    return *this;
}
LocalListener::~LocalListener() = default;
std::expected<LocalListener, std::string> LocalListener::listen(const std::filesystem::path&) {
    return std::unexpected(std::string(kAbsent));
}
std::expected<std::optional<LocalStream>, std::string> LocalListener::accept(std::chrono::milliseconds) {
    return std::unexpected(std::string(kAbsent));
}
void LocalListener::close() noexcept { handle_ = -1; }

std::vector<std::size_t> wait_readable(std::span<const std::intptr_t>, std::chrono::milliseconds) { return {}; }
std::size_t local_socket_path_max() { return 0; }

}  // namespace luban::platform
