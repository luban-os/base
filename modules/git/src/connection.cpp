// The connections of libgit2: a socket or a TLS session of mcpplibs.tinyhttps under libgit2's own HTTP. The proxy is
// passed here, so that libgit2 sees a direct connection and every kind of proxy the rest of base passes is passed.
module luban.git;

import std;
import luban.http;
import mcpplibs.mwrap.libgit2;
import mcpplibs.tinyhttps;

namespace luban::git {

namespace {

using namespace mcpplibs::mwrap::libgit2::macros;
namespace net = mcpplibs::tinyhttps;

struct Connection : git_stream {
    std::string host;
    int port { 0 };
    net::Socket plain;      // http
    net::TlsSocket tls;     // https

    [[nodiscard]] bool secure() const { return encrypted != 0; }
};

int ended_(Failure kind, std::string message) {
    git_error_set_str(GIT_ERROR_NET, message.c_str());
    if (auto* op = Operation::current(); op != nullptr && !op->ended) op->ended = Error{kind, std::move(message)};
    return -1;
}

// Why a connection stopped, said for the call it is of.
int stopped_(const Connection& c, bool idle) {
    const auto& options = Operation::current()->options;
    if (options.stop.stop_requested()) return ended_(Failure::Cancelled, "cancelled");
    if (idle) return ended_(Failure::Network, std::format("{} sent nothing for {} s", c.host, options.idle_timeout_ms / 1000));
    return ended_(Failure::Network, std::format("the connection to {} was closed", c.host));
}

// The words of tinyhttps for a certificate that is not trusted begin so; every other failure of a handshake is the network's.
Failure of_handshake_(std::string_view error) { return error.contains("certificate") ? Failure::Untrusted : Failure::Network; }

int connect_(git_stream* stream) {
    auto& c = *static_cast<Connection*>(stream);
    const auto& op = *Operation::current();
    const auto& options = op.options;
    const int bound = options.connect_timeout_ms;
    const auto where = std::format("{}:{}", c.host, c.port);
    const auto address = std::format("{}://{}/", c.secure() ? "https" : "http", c.port == (c.secure() ? 443 : 80) ? c.host : where);
    auto proxy = luban::http::resolve_proxy(address);
    if (proxy.empty()) proxy = op.proxy;

    c.tls.set_extra_ca_file(op.ca_file);
    c.tls.set_stop(options.stop);
    c.plain.set_stop(options.stop);
    bool up = false;
    if (proxy.empty()) {
        up = c.secure() ? c.tls.connect(c.host.c_str(), c.port, bound, /*verifySsl=*/true) : c.plain.connect(c.host.c_str(), c.port, bound);
    } else {
        auto tunnel = net::proxy_tunnel(net::parse_proxy_url(proxy), c.host, c.port, bound, true, options.stop, op.ca_file);
        if (!tunnel.ok()) return options.stop.stop_requested() ? ended_(Failure::Cancelled, "cancelled") : ended_(Failure::Network, tunnel.error);
        if (!c.secure() && tunnel.proxyTls) return ended_(Failure::Unsupported, "an http address through an https proxy");
        if (!c.secure()) { c.plain = std::move(tunnel.socket); up = true; }
        else up = tunnel.proxyTls ? c.tls.connect_over(std::move(tunnel.proxyTls), c.host.c_str(), true, bound)
                                  : c.tls.connect_over(std::move(tunnel.socket), c.host.c_str(), true, bound);
    }
    if (!up) {
        if (options.stop.stop_requested()) return ended_(Failure::Cancelled, "cancelled");
        if (const auto& why = c.tls.error(); !why.empty()) return ended_(of_handshake_(why), std::format("{}: {}", c.host, why));
        return ended_(Failure::Network, std::format("could not connect to {}{}", where, proxy.empty() ? "" : " through the proxy"));
    }
    if (c.secure()) c.tls.set_idle_timeout(options.idle_timeout_ms);
    else c.plain.set_idle_timeout(options.idle_timeout_ms);
    return 0;
}

std::ptrdiff_t read_(git_stream* stream, void* data, std::size_t size) {
    auto& c = *static_cast<Connection*>(stream);
    const auto length = static_cast<int>(std::min<std::size_t>(size, 1 << 20));
    auto* bytes = static_cast<char*>(data);
    if (!c.secure()) {
        if (!c.plain.wait_before_recv()) return stopped_(c, c.plain.idle_timeout_hit());
        const int n = c.plain.read(bytes, length);
        return n >= 0 ? n : stopped_(c, false);
    }
    while (true) {
        const auto got = c.tls.read_some(bytes, length);
        if (got.status == net::ReadStatus::Data) return got.bytes;
        if (got.status == net::ReadStatus::Eof) return 0;
        if (got.status == net::ReadStatus::Error || c.tls.idle_timeout_hit() || Operation::current()->options.stop.stop_requested())
            return stopped_(c, c.tls.idle_timeout_hit());
        (void)c.tls.wait_readable(100);
    }
}

std::ptrdiff_t write_(git_stream* stream, const char* data, std::size_t size, int) {
    auto& c = *static_cast<Connection*>(stream);
    const auto length = static_cast<int>(std::min<std::size_t>(size, 1 << 20));
    while (true) {
        if (!c.secure() && !c.plain.wait_before_send()) return stopped_(c, c.plain.idle_timeout_hit());
        const int n = c.secure() ? c.tls.write(data, length) : c.plain.write(data, length);
        if (n > 0) return n;
        const bool idle = c.secure() ? c.tls.idle_timeout_hit() : c.plain.idle_timeout_hit();
        if (n < 0 || idle || Operation::current()->options.stop.stop_requested()) return stopped_(c, idle);
        (void)(c.secure() ? c.tls.wait_writable(100) : c.plain.wait_writable(100));
    }
}

int close_(git_stream* stream) {
    auto& c = *static_cast<Connection*>(stream);
    c.tls.close();
    c.plain.close();
    return 0;
}

template<bool Secure>
int open_(git_stream** out, const char* host, const char* port) {
    auto c = std::make_unique<Connection>();
    static_cast<git_stream&>(*c) = {};
    c->version = GIT_STREAM_VERSION;
    c->encrypted = Secure ? 1 : 0;
    c->host = host;
    const std::string_view number = port;
    if (std::from_chars(number.data(), number.data() + number.size(), c->port).ec != std::errc{}) c->port = Secure ? 443 : 80;
    c->connect = connect_;
    c->read = read_;
    c->write = write_;
    c->close = close_;
    c->free = [](git_stream* s) { delete static_cast<Connection*>(s); };
    *out = c.release();
    return 0;
}

}  // namespace

void use_own_sockets() {
    git_stream_registration plain{.version = GIT_STREAM_VERSION, .init = open_<false>, .wrap = nullptr};
    git_stream_registration tls{.version = GIT_STREAM_VERSION, .init = open_<true>, .wrap = nullptr};
    git_stream_register(GIT_STREAM_STANDARD, &plain);
    git_stream_register(GIT_STREAM_TLS, &tls);
}

}  // namespace luban::git
