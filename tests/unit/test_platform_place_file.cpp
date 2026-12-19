// A file of a package is placed as the system the program runs on places it: a hard link or a copy
// on Windows -- an image on Windows too, whose build is for no system -- a symbolic link elsewhere.
import luban.testkit;
import std;
import luban.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace fs = std::filesystem;
namespace tk = luban::testkit;

UTest PlaceFile__APlacedFileIsALinkOrACopyOfTheSystemTheProgramRunsOn{"PlaceFile.APlacedFileIsALinkOrACopyOfTheSystemTheProgramRunsOn", [] {
    auto home = tk::Home::isolated("place-file");
    const auto source = home.root() / "source.txt";
    const auto destination = home.root() / "placed.txt";
    tk::write_file(source, "the package's bytes\n");
    const auto placed = luban::platform::place_file(source, destination);
    expect(fatal(static_cast<bool>(placed.has_value()))) << placed.error();
    expect(eq(tk::read_file(destination), "the package's bytes\n"));
    // A symbolic link is what a POSIX system makes without privilege; Windows makes none (a link
    // that needs a privilege fails there, and a program that recorded one as a copy lost it).
    if (luban::platform::on_windows())
        expect(!static_cast<bool>(fs::is_symlink(destination))) << "a symbolic link was made on Windows";
    else if (!placed->copied)
        expect(static_cast<bool>(fs::is_symlink(destination)));
    if (placed->copied) expect(!static_cast<bool>(fs::is_symlink(destination)));
}};
