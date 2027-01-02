module luban.autostart;

import std;
import nlohmann.json;
import mcpplibs.os;
import luban.platform;

namespace luban::autostart {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using Kind = System::Kind;

namespace {

// The line by which an entry is known to be one of ours and is read back: a comment in each of the three languages. The
// system's own words below it say the same, each by its own rules of quoting.
constexpr std::string_view kMark = "luban.autostart: ";

std::string replaced(std::string_view text, std::initializer_list<std::pair<char, std::string_view>> with) {
    std::string out;
    for (const char c : text) {
        const auto it = std::ranges::find(with, c, &std::pair<char, std::string_view>::first);
        if (it == with.end()) out += c;
        else out += it->second;
    }
    return out;
}

std::string marked(const Entry& e) {
    auto text = Json{{"name", e.name}, {"title", e.title}, {"command", e.command}, {"when", to_string(e.when)}}.dump(-1, ' ', /*ensure_ascii=*/true);
    // `--` ends a comment of XML, and cmd reads a variable in one of its own.
    for (std::size_t at = 0; (at = text.find("--", at)) != std::string::npos; at += 6) text.replace(at, 1, "\\u002d");
    return std::string(kMark) + replaced(text, {{'%', "\\u0025"}});
}

std::optional<Entry> read_back(const std::string& text) {
    const auto at = text.find(kMark);
    if (at == std::string::npos) return std::nullopt;
    const auto from = at + kMark.size();
    const auto line = std::string_view(text).substr(from, text.find('\n', from) - from);
    const auto j = Json::parse(line.substr(0, line.rfind('}') + 1), nullptr, false);
    if (!j.is_object()) return std::nullopt;
    const auto when = when_named(j.value("when", ""));
    if (!when) return std::nullopt;
    return Entry{.name = j.value("name", ""), .title = j.value("title", ""), .command = j.value("command", std::vector<std::string>{}), .when = *when};
}

std::string joined(const std::vector<std::string>& words, auto&& spelled) {
    std::string out;
    for (const auto& w : words) out += (out.empty() ? "" : " ") + spelled(w);
    return out;
}

// A word of systemd's: within quotes, where its specifiers and variables are written twice.
std::string for_systemd(const std::string& word) {
    return '"' + replaced(word, {{'"', "\\\""}, {'\\', "\\\\"}, {'%', "%%"}, {'$', "$$"}, {'\n', "\\n"}}) + '"';
}

std::string unit(const Entry& e) {
    // Started once, and in effect from then on: what the program leaves behind is the unit's, which ends it when the
    // person's units end, and not when the program does. What it leaves may have control groups of its own, beneath the
    // unit's: one of them that comes to its limit does not end the others.
    return std::format("# {}\n[Unit]\nDescription={}\n\n[Service]\nType=oneshot\nRemainAfterExit=yes\nDelegate=yes\nExecStart={}\n\n[Install]\nWantedBy=default.target\n",
                       marked(e), replaced(e.title, {{'%', "%%"}, {'\n', " "}}), joined(e.command, for_systemd));
}

std::string property_list(const Entry& e) {
    const auto plain = [](std::string_view s) { return replaced(s, {{'&', "&amp;"}, {'<', "&lt;"}, {'>', "&gt;"}}); };
    std::string words;
    for (const auto& w : e.command) words += std::format("        <string>{}</string>\n", plain(w));
    // launchd ends all that is in the program's group when the program ends, unless it is told not to.
    return std::format("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                       "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                       "<!-- {} -->\n<plist version=\"1.0\">\n<dict>\n    <key>Label</key>\n    <string>{}</string>\n"
                       "    <key>ProgramArguments</key>\n    <array>\n{}    </array>\n    <key>RunAtLoad</key>\n    <true/>\n"
                       "    <key>AbandonProcessGroup</key>\n    <true/>\n</dict>\n</plist>\n",
                       marked(e), plain(e.name), words);
}

// A word of cmd's, and then of the program's own (CommandLineToArgvW): within quotes, a backslash before a quote is two.
std::string for_cmd(const std::string& word) {
    std::string out{'"'};
    std::size_t slashes = 0;
    for (const char c : word) {
        if (c == '\\') { ++slashes; continue; }
        out.append(c == '"' ? 2 * slashes + 1 : slashes, '\\');
        slashes = 0;
        out += c == '%' ? std::string("%%") : std::string(1, c);
    }
    out.append(2 * slashes, '\\');
    return out + '"';
}

std::string batch(const Entry& e) {
    // In UTF-8, as the paths are; `start` leaves the program behind, and its window is not put before the person's.
    return std::format("@rem {}\r\n@chcp 65001 >nul\r\n@start \"\" /min {}\r\n", marked(e), joined(e.command, for_cmd));
}

fs::path file_of(const System& s, std::string_view name) {
    return s.entries / (std::string(name) + (s.kind == Kind::Systemd ? ".service" : s.kind == Kind::Launchd ? ".plist" : ".cmd"));
}
// What makes systemd start a unit: a link to it, in the directory of what it starts under.
fs::path wanted(const System& s, std::string_view name) { return s.entries / "default.target.wants" / (std::string(name) + ".service"); }

bool named_well(std::string_view name) {
    return !name.empty() && name.size() <= 100 && !name.starts_with('.') &&
           std::ranges::all_of(name, [](unsigned char c) { return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.'; });
}

std::string for_crontab(const Entry& e) {
    return std::format("add this line by `crontab -e`: @reboot {}", joined(e.command, [](const std::string& w) { return replaced(luban::platform::shell_quote(w), {{'%', "\\%"}}); }));
}

// Who this runs as, by the machine's own list: a variable may be another's. Empty: it is not in the list.
std::string person() {
    std::string uid;
    std::ifstream status("/proc/self/status");
    for (std::string line; uid.empty() && std::getline(status, line);)
        if (line.starts_with("Uid:")) std::istringstream(line.substr(4)) >> uid;
    std::ifstream list("/etc/passwd");
    for (std::string line; !uid.empty() && std::getline(list, line);) {
        const auto fields = line | std::views::split(':') | std::views::take(3) | std::ranges::to<std::vector<std::string>>();
        if (fields.size() == 3 && fields[2] == uid) return fields[0];
    }
    return {};
}

// Whether a person's units run without them being logged in; nothing where that is not known.
std::optional<bool> lingers(const System& s) {
    std::error_code ec;
    if (s.lingering.empty()) return std::nullopt;
    return fs::exists(s.lingering, ec);
}

}  // namespace

std::string_view to_string(When when) { return when == When::Boot ? "boot" : "login"; }
std::optional<When> when_named(std::string_view word) {
    if (word == "login") return When::Login;
    if (word == "boot") return When::Boot;
    return std::nullopt;
}

System here() {
    const auto home = luban::platform::get_home_dir();
    std::error_code ec;
    if (luban::platform::on_macos()) return {.kind = Kind::Launchd, .entries = fs::path(home) / "Library/LaunchAgents", .lingering = {}, .missing = {}};
    if (luban::platform::on_windows()) {
        const auto data = mcpplibs::os::env::get("APPDATA");
        return {.kind = Kind::StartupFolder, .entries = fs::path(data ? *data : home + "\\AppData\\Roaming") / "Microsoft/Windows/Start Menu/Programs/Startup", .lingering = {}, .missing = {}};
    }
    // As sd_booted(3) asks it.
    if (!fs::is_directory("/run/systemd/system", ec)) return {.kind = Kind::None, .entries = {}, .lingering = {}, .missing = "systemd does not run here"};
    const auto name = person();
    // The manager of a person's units has no XDG_CONFIG_HOME of their shell's.
    return {.kind = Kind::Systemd, .entries = fs::path(home) / ".config/systemd/user", .lingering = name.empty() ? fs::path{} : fs::path("/var/lib/systemd/linger") / name, .missing = {}};
}

std::expected<void, Refused> can(const System& s, const Entry& e) {
    if (!named_well(e.name)) return std::unexpected(Refused{std::format("'{}' is no name for an entry", e.name), "letters, digits, `-`, `_` and `.`"});
    if (e.command.empty() || !fs::path(e.command.front()).is_absolute()) return std::unexpected(Refused{"the program is stated by its whole path", {}});
    if (std::ranges::any_of(e.command, [](const std::string& w) { return w.contains('\0') || w.contains('\r'); })) return std::unexpected(Refused{"an argument has a character that no entry can hold", {}});
    if (s.kind == Kind::None) return std::unexpected(Refused{std::format("nothing starts programs for a person on this system: {}", s.missing), for_crontab(e)});
    if (s.kind == Kind::StartupFolder && std::ranges::any_of(e.command, [](const std::string& w) { return w.contains('\n'); }))
        return std::unexpected(Refused{"an argument of two lines cannot be stated in the Startup folder", {}});
    if (e.when == When::Boot && s.kind != Kind::Systemd)
        return std::unexpected(Refused{std::format("{} starts a program before anybody logs in for an administrator only", s.kind == Kind::Launchd ? "macOS" : "Windows"), "at login"});
    std::error_code ec;
    if (const auto file = file_of(s, e.name); fs::exists(fs::symlink_status(file, ec)) && !find(s, e.name))
        return std::unexpected(Refused{std::format("{} is there and is not of this program's making", file.string()), "another name, or that file removed"});
    return {};
}

std::expected<Added, Refused> add(const System& s, const Entry& e) {
    if (auto allowed = can(s, e); !allowed) return std::unexpected(allowed.error());
    const auto file = file_of(s, e.name);
    std::error_code ec;
    try {
        fs::create_directories(file.parent_path());
        luban::platform::write_file_atomic(file.string(), s.kind == Kind::Systemd ? unit(e) : s.kind == Kind::Launchd ? property_list(e) : batch(e));
        if (s.kind == Kind::Systemd) {
            const auto link = wanted(s, e.name);
            fs::create_directories(link.parent_path());
            fs::remove(link, ec);
            fs::create_symlink(fs::path("..") / file.filename(), link);
        }
    } catch (const std::exception& error) {
        return std::unexpected(Refused{std::format("{}: {}", file.string(), error.what()), {}});
    }
    Added out{.file = file, .then = {}};
    if (e.when == When::Boot && !lingers(s).value_or(false)) out.then = {"loginctl", "enable-linger"};
    return out;
}

std::optional<Found> find(const System& s, std::string_view name) {
    if (s.kind == Kind::None || !named_well(name)) return std::nullopt;
    const auto file = file_of(s, name);
    const auto text = luban::platform::read_file(file);
    auto entry = text ? read_back(*text) : std::nullopt;
    if (!entry) return std::nullopt;
    Found out{.entry = std::move(*entry), .file = file, .not_yet = {}};
    std::error_code ec;
    if (s.kind == Kind::Systemd && !fs::exists(wanted(s, name), ec)) out.not_yet = std::format("the unit is disabled: {} is not there", wanted(s, name).string());
    else if (out.entry.when == When::Boot && !lingers(s).value_or(true)) out.not_yet = "a person's programs are not started before they log in here: loginctl enable-linger";
    return out;
}

std::expected<bool, std::string> remove(const System& s, std::string_view name) {
    if (!find(s, name)) return false;
    std::error_code ec;
    if (s.kind == Kind::Systemd) fs::remove(wanted(s, name), ec);
    const auto file = file_of(s, name);
    fs::remove(file, ec);
    if (ec) return std::unexpected(std::format("{}: {}", file.string(), ec.message()));
    return true;
}

}  // namespace luban::autostart
