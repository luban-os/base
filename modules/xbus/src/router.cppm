// xbus.router: an openbus router (SPEC.md §5-§8) -- one per host and per
// system. One thread, one poll loop: it reads frame headers and envelopes,
// never a body; it registers, resolves, maps channels, fans out
// publications, links to other routers, and says what it carries
// (bus/stats, bus/topology, bus/verbs, bus/trace).
export module luban.xbus.router;

import std;
export import openbus;
export import luban.xbus.address;

export namespace luban::xbus {

using openbus::Permissions;

struct RouterOptions {
    std::string root;                     // host/<id>, or host/<id>/system/<name>
    std::vector<Address> listen;          // where nodes connect; none: pipes and links only
    Permissions permissions;              // of whoever connects there (SPEC.md §7.6); none written: nothing
    bool shared { false };                // every user of the machine may connect (a system's router); else its owner
    std::filesystem::path log;            // its events, one JSON object a line; empty: none
    std::size_t queue_limit { 16u << 20 };
    // What a node that is placed (`listen` with a place, a system's) may hold at once of each: endpoints, subscriptions, calls
    // and streams it opened. The others are whoever the router works for, and hold what they need.
    std::size_t held_limit { 4096 };
    // How many connections come through one name that places its nodes: the rest is for the others.
    std::size_t placed_limit { 256 };
    // Unset: a router that has been without nodes and links this long exits run().
    std::optional<std::chrono::seconds> idle_exit;
    // Where `bus/system <name>` makes a system's socket (<dir>/<name>.sock):
    // a node connecting there is placed under <root>/system/<name> whatever
    // it says, offers and publishes only under it, and is never a link
    // (SPEC.md §7.5); what else it may do, `permissions` says. Empty: no system sockets.
    struct Systems {
        std::filesystem::path dir;
        Permissions permissions;
    } systems;
};

class Router {
public:
    explicit Router(RouterOptions o);
    ~Router();
    Router(const Router&) = delete;
    Router& operator=(const Router&) = delete;

    // Listens at its addresses; why not, when it cannot.
    std::expected<void, std::string> listen();
    // One name more, whose nodes are placed under <root>/<place> whatever they say: they offer and
    // publish only there, and are never links (a system's, a run's). Until it is forgotten, with every
    // node that came through it. From any thread, the router running.
    std::expected<void, std::string> listen(const Address& at, std::string_view place, Permissions permissions = {});
    void forget(const Address& at);
    // A node, or a router whose hello says `link`, over a pipe the program
    // moves itself (a carrier's channel): feed what arrives into the end.
    // These three may be called from any thread, the router running. What the other side may do here `permissions` says, whatever
    // it is and whatever it says of itself.
    std::shared_ptr<PipeEnd> adopt(Pipe p, Permissions permissions = {});
    // A link to another router: at an address, or over a pipe (this side says hello).
    std::expected<void, std::string> link(const Address& to, Permissions permissions = {});
    std::shared_ptr<PipeEnd> link(Pipe p, Permissions permissions = {});
    // One round: waits at most `timeout_ms` for something to do.
    void run_once(int timeout_ms);
    // Until `stop` (or the idle exit).
    void run(const std::atomic<bool>& stop);

    const std::string& root() const;
    const std::string& id() const;
    std::size_t nodes() const;
    std::size_t links() const;
    std::size_t endpoints() const;
    // bus/topology and bus/stats as they would be answered (tests, embedding).
    std::string topology_json() const;
    std::string stats_json() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A stream of bytes that something else carries: a path of openferry, a serial port. Its functions may wait.
struct Carrier {
    std::function<std::optional<std::size_t>(std::span<char> into, std::chrono::milliseconds most)> read;    // 0: none in time; nothing: it is over
    std::function<bool(std::string_view bytes)>                                                     write;
    std::function<void()>                                                                           end;     // from any thread: the two return
};
enum class Side : std::uint8_t { came, opened };    // another opened it; or this router did, and says hello as a link
// A connection over it, until it ends or the router lets go of it, which may be no more then. It is read here and written on
// a thread of its own, so that one that is slow holds up nobody; one that takes nothing any more is ended.
void carry(Router& router, Carrier of, Permissions permissions, Side side = Side::came);

}  // namespace luban::xbus
