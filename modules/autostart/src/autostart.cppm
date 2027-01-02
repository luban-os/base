// A program that the system starts for a person: when they log in, or when the computer starts, before anybody does.
//
// AN ENTRY IS FILES, and nothing is started to make, read or remove one. What files alone do not do is refused, or named
// in `then` for the caller to do; it is never done in a weaker way instead.
//
// What the program starts and leaves behind is not ended with it. A system that is not this one's is stated by its own
// `System`, which is how every form is tested on any.
export module luban.autostart;

import std;

export namespace luban::autostart {

enum class When {
    Login,    // when the person logs in
    Boot,     // when the computer starts, whoever logs in or nobody
};
std::string_view to_string(When when);
std::optional<When> when_named(std::string_view word);

struct Entry {
    std::string name;                      // of the file: letters, digits, `-`, `_` and `.`
    std::string title;                     // for a person who finds it in a list of the system's
    std::vector<std::string> command;      // the program by its whole path, and its arguments
    When when { When::Login };
    bool operator==(const Entry&) const = default;
};

// Why not, and what a person can do instead.
struct Refused {
    std::string why;
    std::string instead;
};

// What starts programs for a person here, and where it reads what to start.
struct System {
    enum class Kind { Systemd, Launchd, StartupFolder, None } kind { Kind::None };
    std::filesystem::path entries;         // the directory an entry lies in
    std::filesystem::path lingering;       // systemd: there where a person's units run without them being logged in; empty: not known
    std::string missing;                   // Kind::None: what there is not
};
System here();

// Whether an entry can be made, without making one.
std::expected<void, Refused> can(const System& system, const Entry& entry);

struct Added {
    std::filesystem::path file;
    std::vector<std::string> then;         // a command that is still to run for it to take effect; empty: none
};
// The entry, in the place of one of the same name.
std::expected<Added, Refused> add(const System& system, const Entry& entry);

struct Found {
    Entry entry;
    std::filesystem::path file;
    std::string not_yet;                   // why the system does not start it; empty: it does
};
// The entry of this name; nothing where there is none, or where the file of that name is not one of this module's.
std::optional<Found> find(const System& system, std::string_view name);

// Whether there was one. What was started by it goes on.
std::expected<bool, std::string> remove(const System& system, std::string_view name);

}  // namespace luban::autostart
