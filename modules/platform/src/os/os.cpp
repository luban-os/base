// luban.platform:os, what mcpplibs.os answers: one implementation for every target (os.cppm says
// which names are the host units').
module luban.platform;

import std;
import mcpplibs.os;
import luban.runtime.cancellation;

namespace os = mcpplibs::os;

namespace luban::platform {

namespace {

// The program a name names: a place as it is; a bare name on this process's PATH as it is now, as
// the environment the program receives is (with_live_environment, already in `o'). Windows' names
// have no case: its PATH is spelled `Path'.
std::optional<std::filesystem::path> program_on_path_(const os::process::spawn_options& o, const std::string& name) {
    if (os::fs::names_a_place(name)) return os::fs::from_utf8(name);
    const auto is_path = [](std::string_view variable) {
        if (os::host() != os::platform::windows) return variable == "PATH";
        return variable.size() == 4 && std::ranges::equal(variable, std::string_view("PATH"), [](char a, char b) {
            return (a >= 'a' && a <= 'z' ? static_cast<char>(a - 'a' + 'A') : a) == b;
        });
    };
    std::string path;
    for (const auto& [variable, value] : o.env)
        if (is_path(variable) && value) path = *value;
    return os::env::find_executable(name, path);
}

// A program that could not be started is said on the error output, with the system's reason:
// the status alone (127, 126) is also what a program that ran and failed returns.
void say_not_started_(std::string_view name, std::string_view why) {
    std::println(std::cerr, "xlings: cannot start {}: {}", name, why);
}

// What starts argv's program, in `o' (with this process's environment): the program found as
// program_on_path_ says (a command script on Windows, named or found by PATHEXT, is mcpplibs.os'
// to run through cmd.exe or refuse). 0 when `o' is ready, else the status to return.
int prepare_(os::process::spawn_options& o, const std::vector<std::string>& argv) {
    auto program = program_on_path_(o, argv.front());
    if (!program) {
        say_not_started_(argv.front(), "not found on PATH");
        return 127;
    }
    o.program = *program;
    return 0;
}

// Started in a unit of its own that holds the terminal's foreground while it runs, as a shell starts
// a job: a key that interrupts reaches the program and not this one, and a program that reads the
// terminal is not stopped. Where the system cannot give the foreground (an older loader under an
// image) the start is made without it.
os::result<os::process::process> spawn_in_unit_(os::process::spawn_options o) {
    o.own_unit = true;
    o.foreground = true;
    auto p = os::process::process::spawn(o);
    if (!p && p.error().code == os::errc::not_supported) {
        o.foreground = false;
        p = os::process::process::spawn(o);
    }
    return p;
}

// Started with this program's three streams and environment and waited for: its status in the
// shell's convention (128 + n for signal n); unexpected 127 when its program is not found, 126 when
// it cannot be started. `name' is looked for as program_on_path_ says, unless `o.program' is set.
// `quiet': a candidate among others (a shell), whose failure to start is not the caller's answer.
std::expected<int, int> run_inherited_(os::process::spawn_options o, const std::string& name, bool quiet = false) {
    o.in = o.out = o.err = os::process::stdio::inherit;
    if (!o.clear_env) platform_impl::with_live_environment(o);
    if (o.program.empty()) {
        auto program = program_on_path_(o, name);
        if (!program) {
            if (!quiet) say_not_started_(name, "not found on PATH");
            return std::unexpected(127);
        }
        o.program = *program;
    }
    // The program's handle is released before the foreground is taken back (clause 7.20).
    int code = 126;
    {
        auto child = spawn_in_unit_(o);
        if (!child) {
            if (!quiet) say_not_started_(name, child.error().message());
            return std::unexpected(child.error().code == os::errc::not_found ? 127 : 126);
        }
        if (auto status = child->wait()) code = status->shell_code();
    }
    (void)os::process::take_foreground();
    return code;
}

}  // namespace

// argv with a deadline, in a unit of its own that holds the terminal's foreground while it runs
// (openkal 0.26.3, clause 7.20; mcpplibs.os spawn_options::foreground), so an editor or an installer
// drawing progress is not stopped the first time it touches the terminal. Late, the program is asked
// to end, given two seconds, and its unit is then ended whole (124); a unit cannot be asked politely
// (openkal), its program can. The foreground is taken back once it has ended. The program is found
// on this process's PATH as it is now, as the environment it receives is (with_live_environment).
// One implementation for every target.
int run_argv_with_timeout(const std::vector<std::string>& argv, std::chrono::milliseconds limit) {
    if (argv.empty()) return 127;
    os::process::spawn_options o;
    o.argv0 = argv.front();   // as given: a multicall program reads its name there
    o.args.assign(argv.begin() + 1, argv.end());
    o.in = o.out = o.err = os::process::stdio::inherit;
    platform_impl::with_live_environment(o);
    if (const int refused = prepare_(o, argv)) return refused;
    // The program's handle is released before the foreground is taken back: an ended program the
    // system keeps until it is collected is still a member of its unit (openkal 0.26.3, clause 7.20).
    int code = 126;
    {
        auto p = spawn_in_unit_(o);
        if (!p) {
            say_not_started_(argv.front(), p.error().message());
            return p.error().code == os::errc::not_found ? 127 : 126;
        }
        // No limit (a year or more, milliseconds::max()): never late.
        const bool limited = limit < std::chrono::hours(24 * 365);
        std::optional<os::process::exit_status> ended;
        if (!limited) {
            if (auto st = p->wait()) ended = *st;
        } else if (auto st = p->wait_for(limit); st && *st) {
            ended = **st;
        }
        if (!ended && limited) {
            p->terminate();
            if (auto st = p->wait_for(std::chrono::seconds(2)); !st || !*st) {
                p->kill();
                (void)p->wait();
            }
            code = 124;
        } else if (ended) {
            code = ended->shell_code();
        }
    }
    (void)os::process::take_foreground();
    return code;
}

// THE PROGRAM'S STOP WORD (reference architecture D36): one source of a request to end -- Ctrl-C,
// the terminal closing, a caller's SIGTERM, a console's close -- taken over once for the whole
// program. A request asks every long step to stop (luban::runtime::request_stop, which they read at their
// safe points), and with a `grace' the program then ends as the request would have ended it when it
// has not finished by itself within that time; without one the caller ends in its own order (the
// interface returns its cancelled answer).
void take_over_stop(std::optional<std::chrono::milliseconds> grace) {
    static std::optional<std::chrono::milliseconds> g_grace;
    g_grace = grace;
    static std::stop_callback<std::function<void()>> on_request(os::interrupt::token(), std::function<void()>([] {
        luban::runtime::request_stop();
        if (const auto g = g_grace) {
            std::thread([g = *g] {
                std::this_thread::sleep_for(g);
                std::cout.flush();
                std::cerr.flush();
                os::interrupt::end_as_requested();
            }).detach();
        }
    }));
}

std::stop_token stop_token() { return os::interrupt::token(); }

void end_as_requested() {
    std::cout.flush();
    std::cerr.flush();
    os::interrupt::end_as_requested();
}

// A shell command run for nobody (process.cppm): no controlling terminal and the null device for its
// three streams (its callers redirect what it says into logs on the command line), in a unit of its own
// that ends with this program; past `limit` asked to end, then ended whole (124); a request to end this
// program ends the unit and answers 130, and the program then ends by its own policy (take_over_stop).
int run_shell_unattended(const std::string& command, std::optional<std::chrono::milliseconds> limit) {
    std::cout.flush();
    std::cerr.flush();
    os::process::spawn_options o;
    if (on_windows()) {
        auto root = os::env::get("SystemRoot");
        if (!root || root->empty()) {
            say_not_started_("cmd.exe", "SystemRoot is not set: the system's cmd.exe is not known");
            return 126;
        }
        o.program = os::fs::from_utf8(*root) / "System32" / "cmd.exe";
        o.argv0 = "cmd.exe";
        o.one_string = true;
        o.args = {"/d /s /c \"" + command + "\""};
    } else {
        o.program = "/bin/sh";
        o.argv0 = "sh";
        o.args = {"-c", command};
    }
    o.in = o.out = o.err = os::process::stdio::null;
    o.own_unit = true;
    o.no_terminal = true;
    o.bound_lifetime = true;
    platform_impl::with_live_environment(o);
    const auto stop = os::interrupt::token();
    auto p = os::process::process::spawn(o);
    if (!p) {
        say_not_started_("a shell", p.error().message());
        return p.error().code == os::errc::not_found ? 127 : 126;
    }
    const auto deadline = limit ? std::optional(std::chrono::steady_clock::now() + *limit) : std::nullopt;
    const auto end_it = [&] {
        p->terminate();
        if (auto st = p->wait_for(std::chrono::seconds(2)); !st || !*st) {
            p->kill();
            (void)p->wait();
        }
    };
    while (true) {
        auto slice = std::chrono::milliseconds(50);
        if (deadline) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(*deadline - std::chrono::steady_clock::now());
            slice = std::clamp(left, std::chrono::milliseconds(1), slice);
        }
        if (auto st = p->wait_for(slice); st && *st) return (*st)->shell_code();
        if (stop.stop_requested()) { end_it(); return 130; }
        if (deadline && std::chrono::steady_clock::now() >= *deadline) { end_it(); return 124; }
    }
}

// What this program's own state is, the same on every target (process.cppm).
int exit_code(const ExitStatus& s) { return s.exited ? s.code : 128 + s.signal; }

void exit_now(int code) { std::_Exit(code); }

// This process's environment now, set_env_variable's changes included (mcpplibs.os' view is the one
// the program started with). Windows' "=C:=C:\dir" entries are not variables.
std::map<std::string, std::string> environment() {
    std::map<std::string, std::string> env;
    for (const auto& entry : platform_impl::live_environment()) {
        if (entry.empty() || entry.front() == '=') continue;
        const auto eq = entry.find('=', 1);
        if (eq == std::string::npos) continue;
        env[entry.substr(0, eq)] = entry.substr(eq + 1);
    }
    return env;
}

bool stdout_is_terminal() { return os::terminal::interactive(os::terminal::stream::out); }

// The first standard stream that is a terminal decides; with none, nothing can
// stop this program for touching one.
bool in_terminal_foreground() {
    using os::terminal::stream;
    for (const auto s : { stream::in, stream::out, stream::err })
        if (os::terminal::interactive(s)) return os::terminal::foreground(s);
    return true;
}

std::expected<std::optional<std::string>, std::string> read_input_for(std::chrono::milliseconds bound) {
    auto r = os::stdio::read_input_for(bound);
    if (!r) return std::unexpected(r.error().message());
    return *r;
}

// Run as they are, with this process's streams and environment, and waited for (platform.cppm):
// one implementation over mcpplibs.os for every target: a command script on Windows through
// cmd.exe under its rule, every other program directly, its argv joined by the C runtime's rules.
int run_argv(const std::vector<std::string>& argv) {
    if (argv.empty()) return 127;
    std::cout.flush();
    std::cerr.flush();
    os::process::spawn_options o;
    o.argv0 = argv.front();
    o.args.assign(argv.begin() + 1, argv.end());
    platform_impl::with_live_environment(o);
    if (const int refused = prepare_(o, argv)) return refused;
    auto status = run_inherited_(std::move(o), argv.front());
    return status ? *status : status.error();
}

// One command through the first shell that starts (shell_candidates); 127 when none does. On
// Windows cmd.exe is handed `/d /s /c "<command>"` as one line: /s strips that one outer quote pair
// and leaves the command to cmd's own grammar, which the C runtime's quoting would not.
int run_shell_command(std::string_view command, bool interactive) {
    std::cout.flush();
    std::cerr.flush();
    for (const auto& shell : shell_candidates()) {
        const auto argv = shell_command_argv(shell, command, interactive);
        os::process::spawn_options o;
        o.argv0 = shell;
        o.args.assign(argv.begin() + 1, argv.end());
        if (on_windows()) {
            if (shell.find("cmd") != std::string::npos && !interactive) {
                o.one_string = true;
                o.args = {"/d /s /c \"" + std::string(command) + "\""};
            }
        }
        if (auto status = run_inherited_(std::move(o), shell, true)) return *status;
    }
    say_not_started_("a shell", "none of the candidates started (XLINGS_SHELL, the user's, the system's)");
    return 127;
}

// The system's own shell running one command line, with this process's streams and live
// environment. Unlike std::system, it starts the host through one process API on every target.
int run_system_command(std::string_view command) {
    std::cout.flush();
    std::cerr.flush();
    os::process::spawn_options o;
    std::string shell_name;
    if (on_windows()) {
        auto comspec = os::env::get("ComSpec");
        o.program = comspec && !comspec->empty() ? std::filesystem::path(*comspec)
                                                 : std::filesystem::path("cmd.exe");
        shell_name = o.program.string();
        o.one_string = true;
        o.args = {"/d /s /c \"" + std::string(command) + "\""};
    } else {
        o.program = "/bin/sh";
        shell_name = "/bin/sh";
        o.args = {"-c", std::string(command)};
    }
    auto status = run_inherited_(std::move(o), shell_name);
    return status ? *status : status.error();
}

// This program becomes argv's: its image replaced where the system replaces images (Linux,
// macOS), keeping its identity, its terminal and its place among the processes waiting for it,
// with SIGPIPE at its default as a shell starts a program (mcpplibs.os process::exec). In an ok
// image, which replaces no image, the program runs in a unit bound to this one that holds the
// terminal's foreground where this one holds it, a request to end this one is passed on to it, and
// this one ends as it ended (mcpplibs.os 0.4.15). A program run as a child instead (run_argv) was
// in a process group of its own and outlived a TERM to this one: `timeout 5 <shim>` left nvim
// running, holding the caller's pipe (xim-pkgindex#2172). Returns only when it did not: 127 when
// the program is not found, 126 when it cannot be run, and 127 in a native Windows program, whose
// callers run it instead (run_argv).
int become(const std::vector<std::string>& argv) {
    if constexpr (!is_posix && !os::is_image) {
        return 127;
    } else {
        if (argv.empty()) return 127;
        std::cout.flush();
        std::cerr.flush();
        os::process::spawn_options o;
        o.argv0 = argv.front();
        o.args.assign(argv.begin() + 1, argv.end());
        o.in = o.out = o.err = os::process::stdio::inherit;
        platform_impl::with_live_environment(o);
        auto program = program_on_path_(o, argv.front());
        if (!program) return 127;
        o.program = *program;
        auto r = os::process::exec(std::move(o));
        return !r && r.error().code == os::errc::not_found ? 127 : 126;
    }
}

// An interactive shell replaces this program (platform.cppm): the first candidate that starts.
int exec_replace_interactive_shell() {
    for (const auto& shell : shell_candidates()) (void)become({shell, "-i"});
    return 127;   // only reached when no candidate replaced it
}

}  // namespace luban::platform

namespace luban::platform_impl {

namespace {
struct ChildOverlay {
    std::mutex lock;
    std::vector<std::pair<std::string, std::optional<std::string>>> entries;
};
ChildOverlay& child_overlay_() {
    static ChildOverlay overlay;
    return overlay;
}
// Windows' names have no case.
bool same_name_(std::string_view a, std::string_view b) {
    if (os::host() != os::platform::windows) return a == b;
    const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
    return a.size() == b.size() && std::ranges::equal(a, b, [&](char x, char y) { return upper(x) == upper(y); });
}
}  // namespace

void set_child_environment(const std::string& key, std::optional<std::string> value) {
    auto& overlay = child_overlay_();
    std::lock_guard guard(overlay.lock);
    std::erase_if(overlay.entries, [&](const auto& e) { return same_name_(e.first, key); });
    overlay.entries.emplace_back(key, std::move(value));
}

std::optional<std::string> child_environment(const std::string& key) {
    {
        auto& overlay = child_overlay_();
        std::lock_guard guard(overlay.lock);
        for (const auto& [name, value] : overlay.entries)
            if (same_name_(name, key)) return value;
    }
    for (const auto& entry : live_environment()) {
        const auto eq = entry.find('=', 1);
        if (eq != std::string::npos && same_name_(std::string_view(entry).substr(0, eq), key))
            return entry.substr(eq + 1);
    }
    return std::nullopt;
}

// What a program xlings starts inherits: this process's environment now, set_env_variable's
// changes included (os.cppm, live_environment), and the children's overlay over it.
void with_live_environment(os::process::spawn_options& o) {
    o.clear_env = true;
    for (const auto& entry : live_environment()) {
        // Windows' "=C:=C:\\dir" entries are cmd's record of each drive's directory, not variables:
        // a program cmd.exe started has them, and openkal refuses a name that begins with '='.
        if (entry.empty() || entry.front() == '=') continue;
        const auto eq = entry.find('=', 1);
        if (eq == std::string::npos) continue;
        o.env.emplace_back(entry.substr(0, eq), entry.substr(eq + 1));
    }
    auto& overlay = child_overlay_();
    std::lock_guard guard(overlay.lock);
    for (const auto& [name, value] : overlay.entries) {
        std::erase_if(o.env, [&](const auto& e) { return same_name_(e.first, name); });
        if (value) o.env.emplace_back(name, *value);
    }
}

std::optional<std::filesystem::path> program_on_path(const os::process::spawn_options& o, const std::string& name) {
    return luban::platform::program_on_path_(o, name);
}

namespace {

// The system's shell running one command line: `/bin/sh -c <cmd>`, or `cmd.exe /c <cmd>` handed the
// line as it is (cmd's own grammar, not the C runtime's quoting).
os::process::spawn_options shell_(const std::string& cmd) {
    os::process::spawn_options o;
    if (os::host() == os::platform::windows) {
        auto comspec = os::env::get("ComSpec");
        o.program = comspec && !comspec->empty() ? std::filesystem::path(*comspec)
                                                 : std::filesystem::path("cmd.exe");
        o.one_string = true;
        o.args = {"/c", cmd};
    } else {
        o.program = "/bin/sh";
        o.args = {"-c", cmd};
    }
    o.in = os::process::stdio::inherit;
    o.out = os::process::stdio::pipe;
    o.err = os::process::stdio::output;
    with_live_environment(o);
    return o;
}

int code_of_(const os::process::exit_status& s) { return s.by_environment ? -1 : s.code; }

}  // namespace

std::filesystem::path get_executable_path() {
    std::error_code ec;
    const auto image = os::env::image();
    std::filesystem::path image_real;
    if (image) {
        image_real = std::filesystem::canonical(*image, ec);
        if (ec) {
            ec.clear();
            image_real = *image;
        }
    }
    // An image is run by the program a person started (the entry, which is the host door and the
    // shim dispatcher too): that is the program this one starts to run itself again, and the one a
    // stale shim hands its start to. The starter passes it as the image's argv[0] (a package
    // launcher, entry or shim path), also when the process that loaded the image is a runner; the
    // loader names it otherwise. A file that is the image itself is not the program.
    if constexpr (os::is_image) {
        const auto args = os::env::arguments();
        if (!args.empty() && !args.front().empty()) {
            const std::filesystem::path invoked{args.front()};
            if (invoked.has_parent_path()) {
                ec.clear();
                auto real = std::filesystem::canonical(invoked, ec);
                if (!ec && std::filesystem::is_regular_file(real, ec) && !ec
                    && (image_real.empty() || real != image_real))
                    return real;
            }
        }
        if (auto loader = os::env::loader()) {
            ec.clear();
            auto real = std::filesystem::canonical(*loader, ec);
            if (ec) real = *loader;
            if (!real.empty()) return real;
        }
    }
    if (!image || image_real.empty()) return {};
    // An ok package's image, <package>/lib/<arch>/<name>.oke, is started by the package's entry,
    // <package>/bin/<name>: the program a person runs, and the one this program starts to run
    // itself again (the image itself is no program the host starts).
    if constexpr (os::is_image) {
        const auto package = image_real.parent_path().parent_path().parent_path();
        const bool windows = os::host() == os::platform::windows;
        const auto entry = package / "bin" / (image_real.stem().string() + (windows ? ".exe" : ""));
        if (std::filesystem::is_regular_file(entry, ec)) return entry;
    }
    return image_real;
}

int get_pid() {
    auto self = os::process::self();
    return self ? static_cast<int>(self->id) : -1;
}

bool is_process_alive(int pid) {
    if (pid <= 0) return false;
    return os::process::describe(static_cast<std::uint64_t>(pid)).has_value();
}

std::string get_home_dir() {
    if (auto home = os::dirs::home(); home && !home->empty()) return home->string();
    return ".";
}

std::pair<int, std::string> run_command_capture(const std::string& cmd) {
    // Spawned here rather than by os::process::run, which reads the two streams apart.
    auto child = os::process::process::spawn(shell_(cmd));
    if (!child) return {-1, std::string{}};
    std::string output;
    for (;;) {
        auto chunk = child->read_output();
        if (!chunk || chunk->empty()) break;
        output += *chunk;
    }
    auto status = child->wait();
    if (!status) return {-1, output};
    return {status->shell_code(), output};
}

auto spawn_command(const std::string& cmd) -> ProcessHandle {
    auto options = shell_(cmd);
    options.own_unit = true;
    auto started = os::process::process::spawn(options);
    if (!started) return {};
    auto child = std::make_shared<os::process::process>(std::move(*started));
    return ProcessHandle{.pid = static_cast<int>(child->id()), .child = child};
}

auto wait_or_kill(const ProcessHandle& h,
                  runtime::CancellationToken* cancel,
                  std::chrono::milliseconds timeout) -> std::pair<int, std::string> {
    auto* child = static_cast<os::process::process*>(h.child.get());
    if (!child || !child->valid()) return {-1, ""};

    std::string output;
    bool ended_output = false;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    // What is left once it has ended; a descendant still holding the pipe ends the read at once.
    auto drain = [&] {
        while (!ended_output) {
            auto chunk = child->read_output_for(std::chrono::milliseconds{0});
            if (!chunk || !*chunk || (*chunk)->empty()) break;
            output += **chunk;
        }
    };

    while (true) {
        if (!ended_output) {
            auto chunk = child->read_output_for(std::chrono::milliseconds{100});
            if (!chunk) ended_output = true;
            else if (*chunk) {
                if ((*chunk)->empty()) ended_output = true;
                else output += **chunk;
            }
        }
        auto status = ended_output ? child->wait_for(std::chrono::milliseconds{100}) : child->try_wait();
        if (status && *status) {
            drain();
            child->end_unit();
            return {code_of_(**status), output};
        }
        if (!status) return {-1, output};
        if (cancel && cancel->is_cancelled()) break;
        if (std::chrono::steady_clock::now() >= deadline) break;
    }

    // A request first, then by force after a grace period of two seconds.
    child->terminate();
    auto ended = child->wait_for(std::chrono::seconds{2});
    if (!ended || !*ended) {
        child->kill();
        (void)child->wait();
    }
    child->end_unit();
    drain();
    return {-1, output};
}

bool supports_rewrite_output() { return os::terminal::sequences(os::terminal::stream::out); }

bool stderr_is_terminal() { return os::terminal::sequences(os::terminal::stream::err); }

bool stdin_is_terminal() { return os::terminal::interactive(os::terminal::stream::in); }

std::optional<bool> parse_terminal_bg_is_light(std::string_view s) {
    auto p = s.find("rgb:");
    if (p == std::string_view::npos || p + 4 + 14 > s.size()) return std::nullopt;
    auto hex4 = [&](std::size_t off) -> int {
        int v = 0;
        for (int i = 0; i < 4 && off + i < s.size(); ++i) {
            char c = s[off + i];
            int d = (c >= '0' && c <= '9') ? c - '0'
                  : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) return -1;
            v = v * 16 + d;
        }
        return v;  // 16-bit channel, 0..65535
    };
    int r = hex4(p + 4), g = hex4(p + 9), b = hex4(p + 14);
    if (r < 0 || g < 0 || b < 0) return std::nullopt;
    // Rec. 601 luma; threshold at half-bright.
    return (0.299 * r + 0.587 * g + 0.114 * b) > 32768.0;
}

void make_files_executable(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return;
    for (auto it = std::filesystem::directory_iterator(dir, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) (void)set_file_executable(it->path(), true);
    }
}

bool can_write(const std::filesystem::path& p) { return os::fs::writable(p); }

std::wstring named_command_line(std::wstring_view line, std::wstring_view name) {
    // The first word ends at a blank outside quotes; a backslash is a character of it (the C runtime's rule for it alone).
    std::size_t at = 0;
    for (bool quoted = false; at < line.size() && (quoted || (line[at] != L' ' && line[at] != L'\t')); ++at)
        if (line[at] == L'"') quoted = !quoted;
    std::wstring named;
    named.reserve(name.size() + 2 + line.size() - at);
    named.append(L"\"").append(name).append(L"\"").append(line.substr(at));
    return named;
}

}  // namespace luban::platform_impl

namespace luban::platform {

// On POSIX openkal's stream is the descriptor itself (openkal-linux, openkal-macos).
mcpplibs::os::channel::stream stream_of_descriptor(int fd) {
    if constexpr (!is_posix) return {};
    if (fd < 0) return {};
    return mcpplibs::os::channel::stream::adopt(static_cast<std::uintptr_t>(fd));
}
int descriptor_of(const mcpplibs::os::channel::stream& s) {
    if constexpr (!is_posix) return -1;
    return s ? static_cast<int>(s.handle()) : -1;
}

}  // namespace luban::platform
