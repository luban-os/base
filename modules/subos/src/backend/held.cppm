// luban.subos.held: a start openkal holds itself, no backend's program taking part (design
// 2026-12-30-host-independence D312). The places a sandbox comes to (luban.subos.places) are given to
// luban.subos-core as directories, which are openkal's handles; what else of a sandbox openkal answers is asked
// of that package's plan.
export module luban.subos.held;

import std;
import mcpplibs.os;
import luban.subos.places;
import luban.subos.spec;

export namespace luban::subos::held {

namespace os = mcpplibs::os;

// The program finds these places and nothing else, reaches no program outside, and starts in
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

// All that one such start started, ended together.
class Unit {
  public:
    // `argv` within `within`, its program found as the environment finds it, with `env` whole. `input`: the
    // other end of a channel, as the program's input; without one the three streams are this program's.
    static std::expected<Unit, std::string> start(const Within& within, const std::vector<std::string>& argv,
                                                  const std::vector<std::pair<std::string, std::string>>& env,
                                                  const os::channel::endpoint* input = nullptr);
    Unit(Unit&&) noexcept;
    Unit& operator=(Unit&&) noexcept;
    ~Unit();

    std::uint64_t id() const;
    os::result<os::process::exit_status> wait();
    os::result<std::optional<os::process::exit_status>> try_wait();
    void terminate();      // ended, and its status says that it was asked
    void kill();

  private:
    struct State;
    std::unique_ptr<State> state_;
    explicit Unit(std::unique_ptr<State> state);
};

}  // namespace luban::subos::held
