// The SubOS service (design 2026-12-14 D91 to D96): a root presented in process, the verbs of a root
// over the content port, and one writer at a time on an instance.
import luban.testkit;
import std;
import nlohmann.json;
import luban.subos.root;
import luban.subos.roles;
import luban.subos.rootfs;
import luban.subos.service.content;
import luban.subos.service.lock;
import luban.subos.service.present;
import luban.subos.service.root;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace rf = luban::subos::rootfs;
namespace sv = luban::subos::service;

namespace {

nlohmann::json table_of(int generation, const rf::Inputs& links) {
    return nlohmann::json{{"schema", 1}, {"generation", generation}, {"links", rf::to_json(links)}};
}

// A content port that records what it was asked to restore.
class RecordingPort : public sv::ContentPort {
public:
    std::vector<sv::RestoreFrom> asked;
    std::optional<std::string> fail;
    std::expected<void, std::string> restore(const sv::Scope&, const sv::RestoreFrom& from) override {
        asked.push_back(from);
        if (fail) return std::unexpected(*fail);
        return {};
    }
};

}  // namespace

UTest ServicePresent__ARootIsPresentedInProcessAndAFailureLeavesThePreviousGeneration{"ServicePresent.ARootIsPresentedInProcessAndAFailureLeavesThePreviousGeneration", tag{"area:subos"}, clause{"PRESENT-IN-PROCESS"}, clause{"ROOT-PRESENT-FAIL"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("service-present-fail");
    const auto box = home.dir() / "subos/box";
    expect(fatal(static_cast<bool>(luban::subos::root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs))));
    const auto first = sv::present_root(box, table_of(1, {}));
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(eq(first->generation, 1));
    expect(static_cast<bool>(first->changed));
    const auto before = rf::current(box);
    expect(fatal(static_cast<bool>(before.has_value())));

    // The next one cannot lay the root out: a file someone put where /usr is mounted.
    const auto payload = home.dir() / "data/xpkgs/demo-x-probe/1";
    tk::write_file(payload / "bin/probe", "probe sentinel");
    fs::remove_all(box / "rootfs/usr");
    tk::write_file(box / "rootfs/usr", "user data obstructing the root's /usr");
    rf::Inputs links;
    links.programs.push_back({.name = "probe", .target = payload / "bin/probe"});
    links.payloads.push_back(payload);
    const auto failed = sv::present_root(box, table_of(2, links));
    expect(fatal(!static_cast<bool>(failed)));
    expect(eq(rf::current(box), before)) << failed.error();
    expect(eq(tk::read_file(box / "rootfs/usr"), "user data obstructing the root's /usr"));
}};

UTest ServicePresent__AnInstanceThatIsNotARootHasNothingToPresent{"ServicePresent.AnInstanceThatIsNotARootHasNothingToPresent", tag{"area:subos"}, clause{"PRESENT-IN-PROCESS"}, [] {
    auto home = tk::Home::isolated("service-present-view");
    const auto box = home.dir() / "subos/box";
    fs::create_directories(box);
    const auto presented = sv::present_root(box, table_of(1, {}));
    expect(fatal(static_cast<bool>(presented))) << presented.error();
    expect(eq(presented->generation, 0));
    expect(!static_cast<bool>(rf::current(box).has_value()));
    expect(!static_cast<bool>(sv::present_root(home.dir() / "elsewhere/box", table_of(1, {}))));
}};

UTest ServicePresent__AContentTableOfAnotherSchemaIsRefusedWithWhatToDo{"ServicePresent.AContentTableOfAnotherSchemaIsRefusedWithWhatToDo", tag{"area:subos"}, clause{"PRESENT-IN-PROCESS"}, [] {
    auto home = tk::Home::isolated("service-present-schema");
    const auto file = home.dir() / "subos/box/content/next.json";
    tk::write_file(file, R"({"schema": 9})");
    const auto read = sv::read_content_table(file);
    expect(fatal(!static_cast<bool>(read)));
    expect(ne(read.error().find("schema 9"), std::string::npos)) << read.error();
    expect(!static_cast<bool>(sv::read_content_table(home.dir() / "absent.json")));
}};

UTest ServicePresent__ATableThatCannotBePresentedChangesNothing{"ServicePresent.ATableThatCannotBePresentedChangesNothing", tag{"area:subos"}, clause{"PRESENT-IN-PROCESS"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("service-present-table");
    const auto box = home.dir() / "subos/box";
    expect(fatal(static_cast<bool>(luban::subos::root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs))));
    expect(sv::check_content_table(table_of(1, {})).has_value());
    auto odd = table_of(1, {});
    odd["generation"] = "1";
    odd["links"]["payloads"] = "one";
    odd["view"] = {{"schema", 1}};
    const auto presented = sv::present_root(box, odd);
    expect(fatal(!presented.has_value()));
    for (const auto* word : {"`generation`", "`payloads`", "`steps` is missing"}) expect(presented.error().contains(word)) << presented.error();
    expect(!rf::current(box).has_value()) << "nothing was written for it";
    expect(!sv::check_content_table({{"schema", 2}, {"generation", 1}}).has_value());
}};

UTest ServiceRoot__ARollbackSwitchesTheRootAndRestoresThePackagesThroughThePort{"ServiceRoot.ARollbackSwitchesTheRootAndRestoresThePackagesThroughThePort", tag{"area:subos"}, clause{"ROOT-ROLLBACK"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("service-rollback");
    const auto box = home.dir() / "subos/box";
    expect(fatal(static_cast<bool>(luban::subos::root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs))));
    const auto payload = home.dir() / "data/xpkgs/demo-x-probe/1";
    tk::write_file(payload / "bin/probe", "probe sentinel");
    rf::Inputs links;
    links.programs.push_back({.name = "probe", .target = payload / "bin/probe"});
    links.payloads.push_back(payload);
    // The content table the second generation came from is kept as the owner kept it.
    const auto first = sv::present_root(box, table_of(1, {}));
    expect(fatal(static_cast<bool>(first))) << first.error();
    tk::write_file(box / "content/1.json", table_of(1, {}).dump());
    const auto second = sv::present_root(box, table_of(2, links));
    expect(fatal(static_cast<bool>(second))) << second.error();
    expect(eq(second->generation, 2));

    RecordingPort port;
    const auto back = sv::root::rollback(box, std::nullopt, port);
    expect(fatal(static_cast<bool>(back))) << back.error();
    expect(eq(back->from, 2));
    expect(eq(back->to, 1));
    expect(eq(rf::current(box), std::optional<int>{1}));
    expect(eq(port.asked.size(), 1u));
    expect(static_cast<bool>(port.asked[0].source == sv::RestoreFrom::Source::Content));
    expect(eq(port.asked[0].generation, 1));

    // A port that cannot restore the packages leaves the root where it was.
    RecordingPort failing;
    failing.fail = "the store is gone";
    const auto forward = sv::root::rollback(box, std::optional<int>{2}, failing);
    expect(fatal(!static_cast<bool>(forward)));
    expect(ne(forward.error().find("the store is gone"), std::string::npos)) << forward.error();
    expect(eq(rf::current(box), std::optional<int>{1}));
    expect(!static_cast<bool>(sv::root::rollback(box, std::nullopt, port)));   // no earlier generation
}};

UTest ServiceLock__AnInstanceHasOneWriterAtATimeAndTheAnswerNamesIt{"ServiceLock.AnInstanceHasOneWriterAtATimeAndTheAnswerNamesIt", tag{"area:subos"}, clause{"INSTANCE-LOCK"}, [] {
    auto home = tk::Home::isolated("service-lock");
    const auto box = home.dir() / "subos/box";
    auto first = sv::InstanceLock::acquire(box, "xlings");
    expect(fatal(static_cast<bool>(first))) << first.error();
    const auto second = sv::InstanceLock::acquire(box, "luban");
    expect(fatal(!static_cast<bool>(second)));
    expect(ne(second.error().find("xlings"), std::string::npos)) << second.error();
    expect(ne(second.error().find("box"), std::string::npos)) << second.error();
    first->release();
    const auto third = sv::InstanceLock::acquire(box, "luban");
    expect(static_cast<bool>(third)) << third.error();
}};
