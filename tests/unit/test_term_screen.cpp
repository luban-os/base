// luban.term's screen: where the next character goes when a row is full, and where a saved cursor is
// put back on a screen of another size.
import std;
import luban.term;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;

namespace {

constexpr int kRows = 4, kCols = 10;
constexpr std::string_view kFull = "123456789o";   // one row of the screen

std::string row(const luban::term::Screen& s, int r) {
    std::string out;
    for (int c = 0; c < s.cols(); ++c) out += static_cast<char>(s.at(r, c).ch);
    while (out.ends_with(' ')) out.pop_back();
    return out;
}

// What the first two rows hold after a full row, `between`, and three characters more.
std::pair<std::string, std::string> after(std::string_view between) {
    luban::term::Screen s(kRows, kCols);
    s.feed(kFull);
    s.feed(between);
    s.feed("XYZ");
    return {row(s, 0), row(s, 1)};
}

}  // namespace

UTest TermScreen__ACharacterAfterAFullRowBeginsTheNextOneWhateverMovedNothing{"TermScreen.ACharacterAfterAFullRowBeginsTheNextOneWhateverMovedNothing", tag{"area:term"}, [] {
    for (const std::string_view between : {
             "", "\x1b[36m", "\x1b[0;1;38;5;4m",         // colours
             "\x1b[4h\x1b[4l", "\x1b[?25l", "\x1b[?2004h", "\x1b[?7h",   // modes
             "\x1b[6n", "\x1b[5n", "\x1b[c", "\x1b[>c", "\x1b[?u", "\x1b[>1u", "\x1b[?2026$p",   // questions
             "\x1b[2 q", "\x1b[14t", "\x1b]0;title\x07", "\x1b=", "\x1b>", "\x1b(B",
             "\x1b" "7\x1b" "8", "\x1b[s\x1b[u"})        // the place saved, and returned to
        expect(after(between) == std::pair{std::string(kFull), std::string("XYZ")})
            << std::format("after {:?}: {}", between, after(between));
}};

UTest TermScreen__OneAfterAMoveOrAnEditIsWrittenWhereTheCursorIs{"TermScreen.OneAfterAMoveOrAnEditIsWrittenWhereTheCursorIs", tag{"area:term"}, [] {
    expect(after("\r").first == "XYZ456789o");
    expect(after("\x1b[1;1H").first == "XYZ456789o");
    expect(after("\x1b[3D").first == "123456XYZo");
    expect(after("\x1b[K") == std::pair{std::string("123456789X"), std::string("YZ")});
    expect(after("\x1b[X") == std::pair{std::string("123456789X"), std::string("YZ")});
    expect(after("\x1b[B").first == std::string(kFull));
}};

UTest TermScreen__TheWrapOfTheFirstScreenIsThereOnReturnFromTheAlternateOne{"TermScreen.TheWrapOfTheFirstScreenIsThereOnReturnFromTheAlternateOne", tag{"area:term"}, [] {
    luban::term::Screen s(kRows, kCols);
    s.feed(kFull);
    s.feed("\x1b[?1049h");
    s.feed("a");
    expect(s.cursor_row() == 0) << s.cursor_row();
    s.feed("\x1b[?1049l");
    s.feed("XYZ");
    expect(row(s, 0) == kFull && row(s, 1) == "XYZ") << row(s, 0) << row(s, 1);
}};

UTest TermScreen__ACursorSavedOnALargerScreenIsPutBackWithinTheSmallerOne{"TermScreen.ACursorSavedOnALargerScreenIsPutBackWithinTheSmallerOne", tag{"area:term"}, [] {
    for (const std::string_view back : {"\x1b" "8", "\x1b[u"}) {
        luban::term::Screen s(24, 80);
        s.feed("\x1b[24;80H\x1b" "7");
        s.resize(kRows, kCols);
        s.feed(back);
        expect(s.cursor_row() == kRows - 1 && s.cursor_col() == kCols - 1) << s.cursor_row() << s.cursor_col();
        s.feed("x");
        expect(row(s, kRows - 1) == "         x") << row(s, kRows - 1);
    }
    luban::term::Screen s(24, 80);   // a full-screen program, over which the window became smaller
    s.feed("\x1b[24;80H\x1b[?1049h");
    s.resize(kRows, kCols);
    s.feed("\x1b[?1049lx");
    expect(row(s, kRows - 1) == "         x") << row(s, kRows - 1);
}};
