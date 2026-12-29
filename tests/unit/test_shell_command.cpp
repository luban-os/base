import std;
import luban.platform;

import mcpplibs.mtest;
import luban.testkit;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
UTest ShellCommand__BuildsPlatformArguments{"ShellCommand.BuildsPlatformArguments", [] {
    expect(eq(luban::platform::shell_command_argv("/bin/sh", "exit 37", false), (std::vector<std::string>{"/bin/sh", "-c", "exit 37"})));
    expect(eq(luban::platform::shell_command_argv("pwsh.exe", "exit 37", false), (std::vector<std::string>{"pwsh.exe", "-NoLogo", "-NonInteractive",
                                        "-Command", "exit 37"})));
    expect(eq(luban::platform::shell_command_argv("cmd.exe", "exit 37", false), (std::vector<std::string>{"cmd.exe", "/d", "/s", "/c", "exit 37"})));
}};

// One priority chain for both families. Windows honoured XLINGS_SHELL while
// POSIX read only SHELL, so the documented override worked on one platform and
// was silently ignored on the other.
UTest ShellCommand__XlingsShellOverridesOnEveryPlatform{"ShellCommand.XlingsShellOverridesOnEveryPlatform", [] {
    const auto* previous = std::getenv("XLINGS_SHELL");
    const std::string saved = previous ? previous : "";

    luban::platform::set_env_variable("XLINGS_SHELL", "/opt/probe-shell");
    expect(eq(luban::platform::resolve_shell(), "/opt/probe-shell"));
    expect(eq(luban::platform::shell_candidates().front(), "/opt/probe-shell"));

    luban::platform::set_env_variable("XLINGS_SHELL", "");
    // Cleared, so the platform default takes over again -- and whatever it is,
    // the reported shell and the first candidate must be the same string. A
    // second, independent fallback at a call site is how `subos_entering` came
    // to announce a shell the process never started.
    expect(eq(luban::platform::resolve_shell(), luban::platform::shell_candidates().front()));
    expect(!static_cast<bool>(luban::platform::shell_candidates().empty()));

    if (!saved.empty()) {
        luban::platform::set_env_variable("XLINGS_SHELL", saved);
    }
}};

// The shells are those of the system the program runs on now: an image's is the system that loaded
// it, which no build decides. Where the program runs on Windows its first candidate is a Windows
// shell and its quoting is the C runtime's, on any other system a POSIX shell's.
UTest ShellCommand__TheShellsAreTheSystemsTheProgramRunsOn{"ShellCommand.TheShellsAreTheSystemsTheProgramRunsOn", [] {
    const auto* previous = std::getenv("XLINGS_SHELL");
    const std::string saved = previous ? previous : "";
    luban::platform::set_env_variable("XLINGS_SHELL", "");
    const auto candidates = luban::platform::shell_candidates();
    expect(!static_cast<bool>(candidates.empty()));
    if (luban::platform::on_windows()) {
        expect(eq(candidates.back(), "cmd.exe"));
        expect(eq(luban::platform::shell_quote("two words"), "\"two words\""));
    } else {
        expect(eq(candidates.back(), "/bin/sh"));
        expect(eq(luban::platform::shell_quote("two words"), "'two words'"));
    }
    if (!saved.empty()) luban::platform::set_env_variable("XLINGS_SHELL", saved);
}};

// Luban design §A4: a shim's alias that is plain words runs without a shell.
UTest ShellCommand__PlainWordsSplitAndShellSyntaxDoesNot{"ShellCommand.PlainWordsSplitAndShellSyntaxDoesNot", [] {
    using V = std::vector<std::string>;
    const auto split = [](std::string_view c) { return luban::platform::split_plain_words(c); };
    expect(eq(split("/opt/gcc/bin/gcc --sysroot=/x/y -B /a"), (V{"/opt/gcc/bin/gcc", "--sysroot=/x/y", "-B", "/a"})));
    expect(eq(split("prog 'a b' \"c d\" e\\ f"), (V{"prog", "a b", "c d", "e f"})));
    expect(eq(split("prog \"a \\\"q\\\" b\""), (V{"prog", "a \"q\" b"})));
    for (const auto* shell : {"prog | tee x", "prog > out", "prog $HOME", "prog \"$HOME\"", "a; b", "prog *.c",
                              "FOO=1 prog", "prog `id`", "prog 'unclosed", ""})
        expect(!static_cast<bool>(split(shell))) << shell;
}};

// A program another one stands in for is started under the name it is given: with the shim's own, a copy of a runner
// looked beside the shim for its launch record. Behind the name every character is as it was.
UTest CommandLine__TheFirstWordIsTheNameGiven{"CommandLine.TheFirstWordIsTheNameGiven", [] {
    const auto named = [](std::wstring_view line) { return luban::platform::named_command_line(line, LR"(C:\p q\luban.exe)"); };
    expect(named(LR"(luban  run -- "a b" \"c\" d\)") == LR"("C:\p q\luban.exe"  run -- "a b" \"c\" d\)");
    expect(named(LR"("C:\sub os\bin\luban.exe" ls)") == LR"("C:\p q\luban.exe" ls)");
    expect(named(LR"(C:\"sub os"\luban.exe ls)") == LR"("C:\p q\luban.exe" ls)");
    expect(named(LR"("C:\sub os\bin\luban.exe")") == LR"("C:\p q\luban.exe")");
    expect(named(L"luban\tls") == L"\"C:\\p q\\luban.exe\"\tls");
    expect(named(L"") == LR"("C:\p q\luban.exe")");
}};
