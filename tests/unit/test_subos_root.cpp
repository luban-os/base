// What a root instance is, read from its files (luban.subos.root): its declared kind, where its tree
// is. A record that is present and cannot be read is an error, never "a view".
import luban.testkit;
import std;
import luban.subos.root;
import luban.subos.roles;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace root = luban::subos::root;
namespace rl = luban::subos::roles;

UTest SubosRoot__TheKindIsTheOwnersRecordAndAnUnreadableOneIsAnError{"SubosRoot.TheKindIsTheOwnersRecordAndAnUnreadableOneIsAnError", tag{"area:subos"}, clause{"ROOT-KIND-RECORD"}, [] {
    auto home = tk::Home::isolated("subos-root-kind");
    // No record: a view (every instance made before roots).
    auto kind = root::read_kind(home.dir(), "box");
    expect(fatal(static_cast<bool>(kind)));
    expect(*kind == rl::Kind::View);
    // Declared: read back, beside what else the owner wrote.
    tk::write_file(home.dir() / "config/subos/box/instance.json", R"({"presenter":"luban"})");
    expect(fatal(static_cast<bool>(root::declare_kind(home.dir(), "box", rl::Kind::Rootfs))));
    kind = root::read_kind(home.dir(), "box");
    expect(fatal(static_cast<bool>(kind)));
    expect(*kind == rl::Kind::Rootfs);
    expect(ne(tk::read_file(home.dir() / "config/subos/box/instance.json").find("presenter"), std::string::npos));
    // A record that is not one: an error naming the file.
    tk::write_file(home.dir() / "config/subos/odd/instance.json", R"({"kind":"cloud"})");
    auto odd = root::read_kind(home.dir(), "odd");
    expect(fatal(!static_cast<bool>(odd)));
    expect(ne(odd.error().find("instance.json"), std::string::npos)) << odd.error();
    tk::write_file(home.dir() / "config/subos/torn/instance.json", "{");
    expect(!static_cast<bool>(root::read_kind(home.dir(), "torn")));
    // Its tree, on a machine it is not the root of.
    expect(eq(root::tree_of(home.dir(), "box"), home.dir() / "subos/box/rootfs"));
}};
