// luban.subos.confine: one start into a sandbox (session family design, SF7, SF8, C1).
//
// The caller has a sandbox backend's command (xlings' providers compile a sandbox to one; with no
// backend it is the program's own). The kit starts it with a channel at the confined program's
// input, the backend and everything it starts one unit, and holds the program at a handshake on that
// channel until it may run: the program says it arrived, the starter joins the network of the
// namespace the backend made (pasta, for net=nat) and lets it go on, handing it what it needs as
// handles. No program is ever given a descriptor by its number.
export module luban.subos.confine;

import std;
export import mcpplibs.os;
import luban.subos.places;
import luban.subos.spec;

export namespace luban::subos::confine {

namespace os = mcpplibs::os;

// The handshake's words, the first two messages on the confined program's channel.
inline constexpr std::string_view kArrived = "luban.subos.confine: arrived";
inline constexpr std::string_view kGo = "luban.subos.confine: go";

// The network of the namespace the backend made, joined before the program runs (Linux): pasta's
// command without its target, which the kit appends (the namespace's first process). pasta leaves
// once the namespace has no process left.
struct Nat {
    std::vector<std::string> pasta;
};

// The start held by openkal itself, no backend's program taking part (design 2026-12-30-host-independence
// D312): the program finds these places and nothing else, reaches no program outside, and starts in
// `work`. Without `network` it has its own loopback and nothing beyond it.
struct Within {
    std::vector<places::Place> places;
    bool network { true };
    std::string work;
};
// Whether a start can be held so on this system: empty, or what is missing, as luban.subos-core says it.
std::string cannot_hold();
// A sandbox compiled for `Backend::Openkal` as such a start; what of it is made for this start alone is
// made in `own`, an empty directory of the caller's, gone with the start.
std::expected<Within, std::string> within(const spec::SandboxSpec& sandbox, const std::filesystem::path& own);

struct Start {
    // The backend's command, the confined program last; or the program itself, by its path in `within`.
    std::vector<std::string> argv;
    std::optional<Within> within;
    // The environment the backend is started with, whole.
    std::vector<std::pair<std::string, std::string>> env;
    std::optional<Nat> nat;
    // Handles the program receives with the word that lets it go on, in this order (an exchange's
    // two pipes, a gateway's bridge).
    std::vector<os::channel::endpoint> carry_channels;
    std::vector<os::channel::stream> carry_streams;
    // The backend's output and error streams (the program's, unless the backend redirects them).
    os::process::stdio out = os::process::stdio::inherit;
    os::process::stdio err = os::process::stdio::inherit;
    // The unit ends when the starter ends, however it ends.
    bool bound = true;
    // How long the program may take to arrive and its network to be joined.
    std::chrono::milliseconds setup{10000};
};

// The unit of a confined start: the backend's process and all it started, or what openkal holds.
class Unit {
  public:
    explicit Unit(os::process::process backend);
    Unit(Unit&&) noexcept;
    Unit& operator=(Unit&&) noexcept;
    ~Unit();

    std::uint64_t id() const;
    os::result<os::process::exit_status> wait();
    os::result<std::optional<os::process::exit_status>> try_wait();
    void terminate();      // the backend is asked to end, and all it holds ends
    void kill();           // the program is ended
    void end_unit();       // everything of the unit is ended

  private:
    struct State;
    std::unique_ptr<State> state_;
    explicit Unit(std::unique_ptr<State> state);
    friend struct Holding;
};

// A confined program that was let go on: its channel and its unit. Dropping it ends the unit.
class Started {
  public:
    Started(os::channel::endpoint channel, Unit unit);
    Started(Started&&) noexcept = default;
    Started& operator=(Started&&) noexcept = default;
    ~Started();

    os::channel::endpoint& channel() { return channel_; }
    Unit& backend() { return unit_; }

  private:
    os::channel::endpoint channel_;
    Unit unit_;
};

std::expected<Started, std::string> start(Start s);

// A program that knows nothing of its starter, within `within`: started with this program's own streams, and
// waited for. How it ended.
std::expected<os::process::exit_status, std::string> run(const Within& within, const std::vector<std::string>& argv,
                                                         const std::vector<std::pair<std::string, std::string>>& env);

// The confined program's side: its channel once its starter let it go on, and what it carried.
struct Arrived {
    os::channel::endpoint channel;
    std::vector<os::channel::endpoint> channels;
    std::vector<os::channel::stream> streams;
};
std::expected<Arrived, std::string> arrive();

}  // namespace luban::subos::confine
