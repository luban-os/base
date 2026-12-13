// An archive written in process (luban.archive): a tree as a gzip-compressed tar, its links kept as
// links and every entry root's; a list of entries likewise.
import luban.testkit;
import std;
import luban.archive;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace ar = luban::archive;

namespace {
bool gzip_(const fs::path& file) {
    const auto bytes = tk::read_file(file);
    return bytes.size() > 2 && static_cast<unsigned char>(bytes[0]) == 0x1f && static_cast<unsigned char>(bytes[1]) == 0x8b;
}
}  // namespace

UTest ArchiveWrite__ATreeAndAListAreWrittenAsGzipTars{"ArchiveWrite.ATreeAndAListAreWrittenAsGzipTars", tag{"area:image"}, clause{"ARCHIVE-WRITE"}, [] {
    auto home = tk::Home::isolated("archive-write");
    const auto tree = home.root() / "tree";
    tk::write_file(tree / "usr/bin/tool", "#!/bin/sh\n");
    if constexpr (tk::is_posix) fs::create_symlink("usr/bin", tree / "bin");
    const auto out = home.root() / "tree.tar.gz";
    auto written = ar::write_tar_gz(tree, out, ar::ArchiveOwner::Root);
    expect(fatal(static_cast<bool>(written))) << (written ? std::string() : written.error());
    expect(static_cast<bool>(gzip_(out)));

    const std::vector<ar::TarEntry> entries{{.path = "etc", .directory = true},
                                            {.path = "etc/hostname", .content = "box\n"},
                                            {.path = "bin", .link = "usr/bin"}};
    const auto listed = home.root() / "list.tar.gz";
    auto made = ar::write_tar_gz_entries(listed, entries);
    expect(fatal(static_cast<bool>(made))) << (made ? std::string() : made.error());
    expect(static_cast<bool>(gzip_(listed)));
}};

UTest ArchiveWrite__OneFileIsTakenOutByItsName{"ArchiveWrite.OneFileIsTakenOutByItsName", tag{"area:image"}, clause{"ARCHIVE-EXTRACT-FILE"}, [] {
    auto home = tk::Home::isolated("archive-extract");
    const auto out = home.root() / "pkg.tar.gz";
    const std::vector<ar::TarEntry> entries{
        {.path = "pkg-1.0/share/xlings", .content = "not this one"},
        {.path = "pkg-1.0/bin", .directory = true},
        {.path = "pkg-1.0/bin/xlings", .content = "the program", .mode = 0755},
        {.path = "pkg-1.0/bin/link", .link = "xlings"},
    };
    expect(fatal(static_cast<bool>(ar::write_tar_gz_entries(out, entries))));
    // By its name and its directory's.
    auto taken = ar::extract_file(out, "xlings", "bin", home.root() / "taken" / "xlings");
    expect(fatal(static_cast<bool>(taken))) << (taken ? std::string() : taken.error());
    expect(eq(tk::read_file(*taken), "the program"));
    // By its name alone: the first.
    auto first = ar::extract_file(out, "xlings", "", home.root() / "first");
    expect(fatal(static_cast<bool>(first)));
    expect(eq(tk::read_file(*first), "not this one"));
    // A link is not a file; what is not there is said.
    auto missing = ar::extract_file(out, "link", "", home.root() / "link");
    expect(fatal(!static_cast<bool>(missing)));
    expect(ne(missing.error().find("holds no link"), std::string::npos)) << missing.error();
    tk::write_file(home.root() / "plain", "no archive");
    expect(!static_cast<bool>(ar::extract_file(home.root() / "plain", "x", "", home.root() / "x")));
}};
