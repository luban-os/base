// xbus.handover: a program goes on as another one of itself, newer or in another place (openbus.handover@0.1, SPEC.md §13). What
// goes from one to the other is content in files; both sides of it are here, the program's and that of whoever moves it.
export module luban.xbus.handover;

import std;
export import luban.xbus.node;

export namespace luban::xbus {

inline constexpr std::string_view kHandover = "openbus.handover@0.1";
inline constexpr std::string_view kHandoverVariable = "OPENBUS_HANDOVER";

using Moment = std::chrono::system_clock::time_point;

// ── the program ─────────────────────────────────────────────────────

// Where lies what the one before this one saved; nothing: it begins from the beginning, and acts at once.
std::optional<std::filesystem::path> handed_over();

struct Continuing {
    std::string              writes;    // the name of the format it saves in
    std::vector<std::string> reads;     // of those it can go on from
    // Everything it holds is in this directory, by then, and it rests; else why not now, and it goes on. On a thread of its own.
    std::function<std::expected<void, std::string>(const std::filesystem::path& into, Moment by)> save;
    std::function<void()>                   resume;    // nobody came after it: it goes on from where it rested
    std::function<void(std::uint64_t term)> begin;     // the one before it has ended: it acts from here on
    bool                                    waits { handed_over().has_value() };
};
// From here on it may be asked. One that was handed something offers it when it has read that, and acts when `begin` is called;
// one that cannot go on from it ends instead.
std::expected<void, CallError> offer_handover(Node& node, Continuing how);

// ── whoever moves it ────────────────────────────────────────────────

class Handover {
public:
    enum class State : std::uint8_t { acts, rests, waits };    // it rests when it has saved, and waits before it begins
    struct About {
        std::string              writes;
        std::vector<std::string> reads;
        State                    state { State::acts };
    };

    // Of the programs whose paths match, those that can go on as another.
    static std::vector<Handover> among(std::shared_ptr<Node> node, std::string pattern);
    Handover(std::shared_ptr<Node> node, std::string path) : node_(std::move(node)), path_(std::move(path)) {}
    const std::string& path() const { return path_; }

    std::expected<About, std::string>       about() const;
    // The format it saved in; else why not now. It rests until `until` at most and goes on by itself then, for whoever moved it may
    // be gone: who ends it does so before that, and calls it off otherwise.
    std::expected<std::string, std::string> save(const std::filesystem::path& into, Moment by, Moment until) const;
    std::expected<void, std::string>        resume() const;
    std::expected<void, std::string>        begin(std::uint64_t term) const;

private:
    std::shared_ptr<Node> node_;
    std::string           path_;
};

}  // namespace luban::xbus

module :private;

import nlohmann.json;
import openbus;

namespace luban::xbus {

namespace {

using Json  = nlohmann::json;
using State = Handover::State;
using namespace std::chrono_literals;

constexpr std::string_view kStates[] = {"acts", "rests", "waits"};
constexpr auto             kAnswers  = 10s;

std::int64_t number_of(Moment at) { return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count(); }
Moment       moment_of(std::int64_t at) { return Moment{std::chrono::duration_cast<Moment::duration>(std::chrono::milliseconds{at})}; }
std::string  text_of(const Json& what) { return what.dump(-1, ' ', false, Json::error_handler_t::replace); }
// As text of UTF-8, and back: how a path goes in a call on every system.
std::string           text_of_path(const std::filesystem::path& path) { const auto is = path.u8string(); return {is.begin(), is.end()}; }
std::filesystem::path path_of_text(std::string_view text) { return std::filesystem::path{std::u8string{text.begin(), text.end()}}; }

// What of a program is asked, one question at a time.
struct Asked {
    Continuing              how;
    std::mutex              lock;
    std::condition_variable changed;
    State                   state { State::acts };
    bool                    saving { false }, over { false };
    std::uint64_t           rest { 0 };      // which rest it is, counted
    std::jthread            goes_on, work;    // what ends a rest; what saves, and begins the other

    ~Asked() {
        {
            const std::scoped_lock held{lock};
            over = true;
        }
        changed.notify_all();
    }

    static void answer(const Call& call, const Json& what) {
        static_cast<void>(call.reply(text_of(what), static_cast<std::uint16_t>(openbus::Codec::json)));
        static_cast<void>(call.end());
    }
    Json about() {
        const std::scoped_lock held{lock};
        return {{"writes", how.writes}, {"reads", how.reads}, {"state", kStates[std::to_underlying(state)]}};
    }
    bool goes_on_now(std::uint64_t which) {
        {
            const std::scoped_lock held{lock};
            if (state != State::rests || rest != which) return false;
            state = State::acts;
        }
        changed.notify_all();
        if (how.resume) how.resume();
        return true;
    }
    void save(Call call, const std::filesystem::path& into, Moment by, Moment until) {
        {
            const std::scoped_lock held{lock};
            if (saving || state != State::acts) return answer(call, {{"later", state == State::waits ? "it has not begun" : "it is saved already"}});
            saving = true;
        }
        work = std::jthread{[this, call = std::move(call), into, by, until] {
            auto saved = how.save ? how.save(into, by) : std::unexpected(std::string{"it saves nothing"});
            const bool late = saved && std::chrono::system_clock::now() > by;
            std::uint64_t which = 0;
            {
                const std::scoped_lock held{lock};
                saving = false;
                if (saved && !late) state = State::rests, which = ++rest;
            }
            if (!saved) return answer(call, {{"later", saved.error()}});
            if (late) {
                if (how.resume) how.resume();
                return answer(call, {{"later", "it took longer than was given"}});
            }
            goes_on = std::jthread{[this, until, which] {
                std::unique_lock held{lock};
                if (changed.wait_until(held, until, [&] { return over || state != State::rests || rest != which; })) return;
                held.unlock();
                static_cast<void>(goes_on_now(which));
            }};
            answer(call, {{"saved", how.writes}});
        }};
    }
    void resume(const Call& call) {
        std::uint64_t which = 0;
        {
            const std::scoped_lock held{lock};
            which = rest;
        }
        static_cast<void>(goes_on_now(which));    // one that acts goes on as it is
        answer(call, Json::object());
    }
    void begin(const Call& call, std::uint64_t term) {
        {
            const std::scoped_lock held{lock};
            if (state != State::waits) return answer(call, {{"no", "it has begun already"}});
            state = State::acts;
        }
        if (how.begin) how.begin(term);
        answer(call, Json::object());
    }
};

std::expected<Json, std::string> asked(Node& node, const std::string& path, const Json& what, std::chrono::milliseconds most) {
    const auto said = node.call(path, text_of(what), most, static_cast<std::uint16_t>(openbus::Codec::json));
    if (!said) return std::unexpected(said.error().message.empty() ? std::string{openbus::name_of(said.error().code)} : said.error().message);
    auto is = said->empty() ? Json{} : Json::parse(said->front(), nullptr, false);
    if (!is.is_object()) return std::unexpected("its answer is none");
    for (const auto* why : {"later", "no"})
        if (is.contains(why)) return std::unexpected(is[why].is_string() ? is[why].get<std::string>() : std::string{"it does not say why"});
    return is;
}

}  // namespace

std::optional<std::filesystem::path> handed_over() {
    const char* at = std::getenv(std::string{kHandoverVariable}.c_str());
    return at && *at ? std::optional{path_of_text(at)} : std::nullopt;
}

std::expected<void, CallError> offer_handover(Node& node, Continuing how) {
    auto of   = std::make_shared<Asked>();
    of->how   = std::move(how);
    of->state = of->how.waits ? State::waits : State::acts;
    return node.offer("node/" + node.id() + "/handover", {.verb = "handover", .effect = "reversible", .interfaces = {std::string{kHandover}}}, [of](Call call) {
        const auto with = Json::parse(call.body(), nullptr, false);
        const auto text = [&](const char* name) { return with.is_object() && with.contains(name) && with[name].is_string() ? with[name].get<std::string>() : std::string{}; };
        const auto number = [&](const char* name) -> std::int64_t { return with.is_object() && with.contains(name) && with[name].is_number_integer() ? with[name].get<std::int64_t>() : 0; };
        const auto what = text("do");
        if (what == "about") Asked::answer(call, of->about());
        else if (what == "save" && !text("into").empty() && number("by") > 0 && number("until") >= number("by")) of->save(std::move(call), path_of_text(text("into")), moment_of(number("by")), moment_of(number("until")));
        else if (what == "resume") of->resume(call);
        else if (what == "begin" && number("term") > 0) of->begin(call, static_cast<std::uint64_t>(number("term")));
        else static_cast<void>(call.fail(openbus::ErrorCode::malformed, "it is asked to `about`, `save` into a directory by a moment and until another, `resume`, or `begin` with a term"));
    });
}

std::vector<Handover> Handover::among(std::shared_ptr<Node> node, std::string pattern) {
    std::vector<Handover> out;
    for (auto& one : node->resolve(std::move(pattern), std::string{kHandover}).value_or(std::vector<Resolved>{})) out.emplace_back(node, std::move(one.path));
    return out;
}

std::expected<Handover::About, std::string> Handover::about() const {
    const auto is = asked(*node_, path_, {{"do", "about"}}, kAnswers);
    if (!is) return std::unexpected(is.error());
    About out;
    if (const auto it = is->find("writes"); it != is->end() && it->is_string()) out.writes = it->get<std::string>();
    if (const auto it = is->find("reads"); it != is->end() && it->is_array())
        for (const auto& one : *it)
            if (one.is_string()) out.reads.push_back(one.get<std::string>());
    if (const auto it = is->find("state"); it != is->end() && it->is_string())
        if (const auto at = std::ranges::find(kStates, it->get<std::string>()); at != std::end(kStates)) out.state = static_cast<State>(at - std::begin(kStates));
    return out;
}

std::expected<std::string, std::string> Handover::save(const std::filesystem::path& into, Moment by, Moment until) const {
    const auto most = std::chrono::ceil<std::chrono::milliseconds>(by - std::chrono::system_clock::now()) + 2s;
    if (most <= 2s || until < by) return std::unexpected("there is no time for it");
    const auto is = asked(*node_, path_, {{"do", "save"}, {"into", text_of_path(into)}, {"by", number_of(by)}, {"until", number_of(until)}}, most);
    if (is && is->contains("saved") && (*is)["saved"].is_string()) return (*is)["saved"].get<std::string>();
    // Whether it rests or not is not known: it is not to rest for this one.
    static_cast<void>(resume());
    return std::unexpected(is ? std::string{"its answer is none"} : is.error());
}

std::expected<void, std::string> Handover::resume() const {
    return asked(*node_, path_, {{"do", "resume"}}, kAnswers).transform([](const Json&) {});
}

std::expected<void, std::string> Handover::begin(std::uint64_t term) const {
    return asked(*node_, path_, {{"do", "begin"}, {"term", term}}, kAnswers).transform([](const Json&) {});
}

}  // namespace luban::xbus
