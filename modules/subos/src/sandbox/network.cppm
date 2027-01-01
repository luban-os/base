export module luban.subos.network;

import std;
import luban.platform;
import luban.subos.home_view;

export namespace luban::subos::network {

inline constexpr std::uint16_t GATEWAY_PORT { 1080 };
struct Proxy {
    std::string host;
    std::uint16_t port { 0 };
};
// No authentication, BIND, UDP ASSOCIATE or local target-name resolution.
// Credentials in the URL are rejected rather than logged or guessed.
std::expected<Proxy, std::string> parse_proxy(std::string_view url);
struct ResolvedProxy {
    Proxy declared;
    std::vector<luban::platform::network::Address> addresses;
};
std::expected<ResolvedProxy, std::string> resolve_proxy(std::string_view url);

struct Event {
    std::uint64_t connection { 0 };
    std::string event;                       // connect-attempt | proxy-result | denied
    std::string target;
    unsigned port { 0 };
    bool remote_dns { false };               // SOCKS domain passed as-is to the declared proxy
    std::string reason;
};

class Relay {
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

public:
    explicit Relay(ResolvedProxy proxy);
    Relay(Relay&&) noexcept;
    Relay& operator=(Relay&&) noexcept;
    Relay(const Relay&) = delete;
    ~Relay();
    // Takes ownership of accepted socket descriptors from the private netns.
    bool add(int client);
    std::vector<luban::platform::PollFd> fds() const;
    // Every outbound attempt is audited before connecting; result is audited
    // before acknowledging the SOCKS CONNECT. False terminates that stream.
    void tick(const std::function<bool(const Event&)>& audit);
    void stop();
};

// A program in a network of its own asks for names at this address, where pasta answers with the host's
// resolver. The host's own is often one on its loopback (systemd-resolved's 127.0.0.53), which is out of
// reach from there.
inline constexpr std::string_view RESOLVER { "169.254.1.1" };
// The host's configuration for such a network: RESOLVER first, without what is on a loopback.
std::string resolver_for_nat(std::string_view host);
// Written where the sandbox is given it from (HomeView::nat_resolver), before one with net=nat is compiled.
void place_resolver(const HomeView& home);

// Runs in a dedicated process inside an already private, loopback-only netns.
// Sends accepted fds over the private control channel; never opens an uplink.
// The channel is created before isolation and never reaches sandbox commands.
int gateway_run(int channel, int listener);

}  // namespace luban::subos::network
