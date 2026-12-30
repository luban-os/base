// A root's view carried out from its plan (luban.subos.root_view; opensubos content table, `view`):
// the homes it stands in for become private skeletons, each step is carried out in order, and the
// view says what it is as data that another program takes over unchanged.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.root_view;
import luban.subos.rootfs;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace view = luban::subos::root_view;
using Json = nlohmann::json;

namespace {

// A home with one payload and a scope whose generation's /usr exists; the plan its owner would make.
Json a_plan(const fs::path& home) {
    const auto payload = home / "data/xpkgs/fixture-x-tool/1.0.0";
    tk::write_file(payload / "bin/tool", "tool");
    const auto instance = home / "subos/box";
    fs::create_directories(instance / "generations/1/usr/bin");
    const auto guest = home.string();
    return {{"schema", 1}, {"owner", {{"scope", "box"}}}, {"scope", "box"},
            {"stage", (home / "run/subos/box").string()}, {"instance", instance.string()},
            {"generation", 1}, {"generation_usr", (instance / "generations/1/usr").string()},
            {"skeleton", {"data/xpkgs", "subos", "bin"}},
            {"homes", {guest}},
            {"mounts", {{{"source", payload.string()}, {"destination", payload.string()}}}},
            {"steps", {
                {{"op", "bind"}, {"home", guest}, {"source", payload.string()}, {"destination", payload.string()}},
                {{"op", "instance"}, {"home", guest}, {"destination", (home / "subos/box").string()}},
                {{"op", "link"}, {"home", guest}, {"path", "subos/current"}, {"target", "box"}},
                {{"op", "document"}, {"home", guest}, {"destination", (home / ".xlings.json").string()},
                 {"value", {{"activeSubos", "box"}}}},
            }}};
}

bool bound(const view::View& v, const fs::path& destination) {
    return std::ranges::any_of(v.bindings(), [&](const auto& b) { return b.destination == destination; });
}

}  // namespace

UTest RootView__APlanIsCarriedOutInOrderAndTakenOverAsData{"RootView.APlanIsCarriedOutInOrderAndTakenOverAsData", tag{"area:subos"}, clause{"ROOT-VIEW-PLAN"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "a root's view is a Linux root's").str());
    auto home = tk::Home::isolated("root-view-plan");
    const auto dir = fs::canonical(home.dir());
    const auto plan = a_plan(dir);
    auto prepared = view::prepare(plan);
    expect(fatal(static_cast<bool>(prepared))) << (prepared ? std::string() : prepared.error());
    auto& v = **prepared;

    // The home is a skeleton of the plan's directories; the payload, the instance's generation
    // and the root's /usr are bound; the document is a file of the stage, bound where it is read.
    expect(fatal(ge(v.bindings().size(), 5u)));
    const auto skeleton = v.bindings().front().source;
    expect(eq(v.bindings().front().destination, dir));
    expect(static_cast<bool>(fs::is_directory(skeleton / "data/xpkgs")));
    expect(eq(fs::read_symlink(skeleton / "subos/current"), fs::path("box")));
    expect(bound(v, dir / "data/xpkgs/fixture-x-tool/1.0.0"));
    expect(bound(v, "/usr"));
    expect(bound(v, dir / "subos/box/root.gen/1/usr"));
    expect(eq(fs::read_symlink(v.private_instance() / "root"), fs::path("root.gen/1")));
    const auto doc = std::ranges::find(v.bindings(), dir / ".xlings.json", [](const auto& b) { return b.destination; });
    expect(fatal(ne(doc, v.bindings().end())));
    expect(eq(Json::parse(tk::read_file(doc->source)).value("activeSubos", ""), "box"));
    expect(eq(v.owner().value("scope", ""), "box"));

    // Another program takes it over as it is: the same bindings, the same owner.
    auto taken = view::adopt(v.state());
    expect(fatal(static_cast<bool>(taken)));
    expect(eq((*taken)->bindings().size(), v.bindings().size()));
    expect(eq((*taken)->owner().value("scope", ""), "box"));
    v.close();
    expect(!static_cast<bool>(fs::exists(skeleton)));
}};

UTest RootView__APlansProblemsAreAllSaidBeforeAnythingIsMade{"RootView.APlansProblemsAreAllSaidBeforeAnythingIsMade", tag{"area:subos"}, clause{"ROOT-VIEW-PLAN"}, [] {
    expect(view::problems(a_plan(tk::Home::isolated("root-view-problems").dir())).empty());
    expect(eq(view::problems(Json::object()).size(), 6u)) << "each field it lacks";
    auto odd = a_plan(tk::Home::isolated("root-view-odd").dir());
    odd["steps"][0].erase("source");
    odd["steps"].push_back({{"op", "teleport"}, {"home", "/xlings"}});
    odd["steps"].push_back({{"op", "document"}, {"home", "/xlings"}, {"destination", "/xlings/x"}, {"value", 3}});
    odd["mounts"][0]["destination"] = 7;
    const auto said = view::problems(odd);
    expect(fatal(eq(said.size(), 4u)));
    expect(said[0].contains("`destination` is number")) << said[0];
    expect(said[1].contains("`source` is missing")) << said[1];
    expect(eq(said[2], std::string("unknown root view step: teleport")));
    expect(said[3].contains("`value` is number, not object")) << said[3];
}};

UTest RootView__AStepItDoesNotKnowIsRefused{"RootView.AStepItDoesNotKnowIsRefused", tag{"area:subos"}, clause{"ROOT-VIEW-PLAN"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "a root's view is a Linux root's").str());
    auto home = tk::Home::isolated("root-view-unknown");
    auto plan = a_plan(fs::canonical(home.dir()));
    plan["steps"].push_back({{"op", "mount-anything"}, {"home", home.dir().string()}});
    auto prepared = view::prepare(plan);
    expect(fatal(!static_cast<bool>(prepared)));
    expect(ne(prepared.error().find("unknown root view step: mount-anything"), std::string::npos)) << prepared.error();
    // Nothing of it is left behind.
    std::error_code ec;
    expect(eq(std::distance(fs::directory_iterator(home.dir() / "run/subos/box", ec), fs::directory_iterator()), 0));
}};

UTest RootView__APlanWithoutItsGenerationTakesTheRootsCurrentOne{"RootView.APlanWithoutItsGenerationTakesTheRootsCurrentOne", tag{"area:subos"}, clause{"ROOT-VIEW-PLAN"}, [] {
    if constexpr (!tk::is_posix) skip((std::ostringstream{} << "a root's view is a Linux root's").str());
    auto home = tk::Home::isolated("root-view-current");
    auto plan = a_plan(fs::canonical(home.dir()));
    plan.erase("generation");
    plan.erase("generation_usr");
    // Made before its presenter committed a generation: there is none to see yet.
    auto prepared = view::prepare(plan);
    expect(fatal(!static_cast<bool>(prepared)));
    expect(ne(prepared.error().find("root has no checked immutable generation"), std::string::npos)) << prepared.error();
}};

UTest ContentTable__LinksAreTheRootsInputsBothWays{"ContentTable.LinksAreTheRootsInputsBothWays", tag{"area:subos"}, clause{"CONTENT-TABLE-LINKS"}, [] {
    namespace rf = luban::subos::rootfs;
    rf::Inputs in;
    in.programs = {{"tool", "/h/data/xpkgs/x-x-tool/1.0.0/bin/tool"}};
    in.libraries = {{"libz.so.1", "/h/data/xpkgs/x-x-zlib/1.3/lib/libz.so.1"}};
    in.payloads = {"/h/data/xpkgs/x-x-tool/1.0.0"};
    in.runtime = {{"glibc/libc.so.6", "/h/data/xpkgs/x-x-glibc/2.44/lib/libc.so.6"}};
    in.sysroot_usr = "/h/subos/box/usr";
    in.sysroot_lib = "/h/subos/box/lib";
    in.sysroot_share = "/h/subos/box/share";
    const auto links = rf::to_json(in);
    auto back = rf::inputs_from_json(links);
    expect(fatal(static_cast<bool>(back))) << (back ? std::string() : back.error());
    expect(eq(rf::to_json(*back).dump(), links.dump()));
    // A table without one of its parts is refused, naming the part.
    auto missing = links;
    missing.erase("payloads");
    auto refused = rf::inputs_from_json(missing);
    expect(fatal(!static_cast<bool>(refused)));
    expect(ne(refused.error().find("`payloads`"), std::string::npos)) << refused.error();
}};
