// A root's generations (design 2026-12-31 D324 to D331): one pointer says which is in effect; its view and the facts
// it was made from are found by that number, are whole or not there, and do not change afterwards.
import luban.testkit;
import std;
import nlohmann.json;
import mcpplibs.os;
import luban.platform;
import luban.subos.root;
import luban.subos.root_etc;
import luban.subos.roles;
import luban.subos.rootfs;
import luban.subos.service.generation;
import luban.subos.service.present;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace rf = luban::subos::rootfs;
namespace sv = luban::subos::service;
using json = nlohmann::json;
using Why = sv::Refusal::Why;

namespace {

// A home with one system `box`, whose packages are directories of the store.
struct Box {
    tk::Home home;
    fs::path dir;
    std::vector<std::string> packages;

    explicit Box(std::string_view name) : home(tk::Home::isolated(std::string(name))), dir(home.dir() / "subos/box") {
        if constexpr (!tk::is_posix) skip("a root's generations are a Linux root's");
        expect(fatal(luban::subos::root::declare_kind(home.dir(), "box", luban::subos::roles::Kind::Rootfs).has_value()));
        tk::write_file(dir / "usr/share/factory/etc/os-release", "VERSION=1\n");
    }
    fs::path package(const std::string& name) const {
        const auto payload = home.dir() / "data/xpkgs" / ("demo-x-" + name) / "1";
        tk::write_file(payload / "bin" / name, name);
        return payload;
    }
    // The facts of the system with `packages`.
    sv::Facts facts(std::string reason = "a change") const {
        rf::Inputs links{.sysroot_usr = dir / "usr", .sysroot_lib = dir / "lib", .sysroot_share = dir / "share"};
        json selection{{"format", 1}, {"packages", json::object()}};
        for (const auto& name : packages) {
            const auto payload = package(name);
            links.programs.push_back({.name = name, .target = payload / "bin" / name});
            selection["packages"]["demo:" + name] = {{"active", "1"}};
        }
        return {.content = {{"schema", 1}, {"generation", 1}, {"links", rf::to_json(links)}}, .selection = std::move(selection),
                .origin = {{"reason", std::move(reason)}, {"asked_by", "person"}}};
    }
    sv::Prepared prepare() const {
        auto made = sv::prepare(dir, facts());
        expect(fatal(made.has_value())) << made.error();
        return *made;
    }
    int change(std::string name) {
        packages.push_back(std::move(name));
        const auto made = prepare();
        const auto taken = sv::take(dir, made.number, made.base);
        expect(fatal(taken.has_value())) << taken.error().text;
        return taken->number;
    }
    bool shows(int generation, const std::string& program) const {
        std::error_code none;
        return fs::exists(fs::symlink_status(rf::view_dir(dir, generation) / "usr/bin" / program, none));
    }
};

// Everything that says which generation is in effect says the same one.
std::string disagreement(const fs::path& dir) {
    const int now = rf::current(dir).value_or(0);
    if (now == 0) return {};
    const auto facts = sv::facts_of(dir, now);
    if (!facts) return std::format("generation {} is in effect without its facts", now);
    if (facts->content.value("generation", 0) != now) return std::format("generation {} has the content of {}", now, facts->content.value("generation", 0));
    std::set<std::string> said, shown;
    const auto& packages = facts->selection["packages"];
    for (auto it = packages.begin(); it != packages.end(); ++it) said.insert(it.key().substr(5));
    std::error_code none;
    for (const auto& e : fs::directory_iterator(rf::view_dir(dir, now) / "usr/bin", none)) shown.insert(e.path().filename().string());
    if (said != shown) return std::format("generation {}: {} packages are said and {} are shown", now, said.size(), shown.size());
    if (auto whole = rf::validate_generation(dir, now); !whole) return whole.error();
    return {};
}

// Before the cases: started with XTEST_GENERATIONS=<home>, this program changes the system there until it is ended.
[[maybe_unused]] const bool kChanges = [] {
    const char* home = std::getenv("XTEST_GENERATIONS");
    if (!home || !*home) return false;
    const auto dir = fs::path(home) / "subos/box";
    for (int i = 0;; ++i) {
        rf::Inputs links{.sysroot_usr = dir / "usr"};
        json selection{{"format", 1}, {"packages", json::object()}};
        for (int k = 0; k <= i % 7; ++k) {
            const auto name = std::format("p{}", k);
            links.programs.push_back({.name = name, .target = fs::path(home) / "data/xpkgs" / ("demo-x-" + name) / "1/bin" / name});
            selection["packages"]["demo:" + name] = {{"active", "1"}};
        }
        auto made = sv::prepare(dir, {.content = {{"schema", 1}, {"generation", 1}, {"links", rf::to_json(links)}}, .selection = selection});
        if (!made) { std::println(std::cerr, "prepare: {}", made.error()); std::_Exit(3); }
        if (auto taken = sv::take(dir, made->number, made->base); !taken) { std::println(std::cerr, "take: {}", taken.error().text); std::_Exit(4); }
        (void)sv::collect(dir);
    }
    return true;
}();

}  // namespace

UTest Generation__APreparedOneIsWholeAndNotInEffectUntilItIsTaken{"Generation.APreparedOneIsWholeAndNotInEffectUntilItIsTaken", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-prepared");
    expect(eq(box.change("one"), 1));
    box.packages.push_back("two");
    const auto made = box.prepare();
    expect(eq(made.number, 2));
    expect(eq(made.base, 1));
    expect(eq(rf::current(box.dir), std::optional{1}));
    // A released program lists the numbers of root.gen: this one is none of them.
    expect(eq(rf::generations(box.dir), std::vector{1}));
    expect(eq(rf::prepared(box.dir), std::vector{2}));
    expect(fs::exists(fs::symlink_status(made.usr / "bin/two")));
    const auto facts = sv::facts_of(box.dir, 2);
    expect(fatal(facts.has_value()));
    expect(facts->selection["packages"].contains("demo:two"));
    expect(eq(facts->origin.value("base", 0), 1));

    const auto all = sv::generations_of(box.dir);
    expect(fatal(eq(all.all.size(), 2u)));
    expect(eq(sv::word(all.all[1].state), "prepared"));
    expect(eq(all.all[1].asked_by, "person"));

    const auto taken = sv::take(box.dir, 2, 1);
    expect(fatal(taken.has_value())) << taken.error().text;
    expect(eq(taken->previous, 1));
    expect(eq(rf::generations(box.dir), std::vector{1, 2}));
    expect(eq(disagreement(box.dir), ""));
    // What programs of before read says the same.
    expect(eq(json::parse(tk::read_file(box.dir / "generations/2.content.json")).value("content", 0), 2));
    expect(eq(tk::read_file(box.dir / "content/current"), "2\n"));
}};

UTest Generation__WhatIsTheSameIsNoNewOneAndOneFactMoreIs{"Generation.WhatIsTheSameIsNoNewOneAndOneFactMoreIs", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-same");
    expect(eq(box.change("one"), 1));
    const auto again = box.prepare();
    expect(eq(again.number, 1));
    expect(!again.changed);
    // The view is the same and the selection is not: `configured` says more now.
    auto facts = box.facts();
    facts.selection["configured"] = {{"demo:one@1", 2}};
    const auto made = sv::prepare(box.dir, facts);
    expect(fatal(made.has_value())) << made.error();
    expect(eq(made->number, 2));
    expect(made->changed);
    expect(fatal(sv::take(box.dir, 2, 1).has_value()));
    // Neither differs, and it is of another edition.
    facts.origin["of"] = {{"edition", {{"ref", "demo:edition@2"}}}};
    const auto moved = sv::prepare(box.dir, facts);
    expect(fatal(moved.has_value())) << moved.error();
    expect(moved->changed);
    expect(fatal(sv::take(box.dir, moved->number, 2).has_value()));
    facts.origin["reason"] = "another reason";
    const auto same = sv::prepare(box.dir, facts);
    expect(fatal(same.has_value())) << same.error();
    expect(!same->changed) << "why it was asked makes no difference";
}};

// The home's document in the view names every environment of the home and the client that keeps it: another system beside
// this one, or a newer client, is no change of it, and going back stays at the generation gone back to.
UTest Generation__WhatIsAroundTheSystemIsNoChangeOfIt{"Generation.WhatIsAroundTheSystemIsNoChangeOfIt", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-around");
    expect(eq(box.change("one"), 1));
    const auto with = [&](json home) {
        auto facts = box.facts();
        facts.content["view"] = {{"stage", "/stage"}, {"instance", box.dir.string()}, {"skeleton", json::array()}, {"homes", json::array({"/xlings"})},
                                 {"mounts", json::array()},
                                 {"steps", json::array({{{"op", "document"}, {"home", "/xlings"}, {"destination", "/xlings/.xlings.json"}, {"value", std::move(home)}}})}};
        auto made = sv::prepare(box.dir, std::move(facts));
        expect(fatal(made.has_value())) << made.error();
        return *made;
    };
    const auto first = with({{"mirror", "CN"}, {"subos", {{"box", 1}}}, {"version", "1"}});
    expect(fatal(first.changed));
    expect(fatal(sv::take(box.dir, first.number, first.base).has_value()));
    expect(!with({{"mirror", "CN"}, {"subos", {{"box", 1}, {"other", 1}}}, {"version", "2"}, {"upgrade", {{"to", "2"}}}}).changed);
    expect(with({{"mirror", "GLOBAL"}, {"subos", {{"box", 1}}}, {"version", "1"}}).changed) << "a setting its programs read is one";
}};

UTest Generation__WhatChangesInTheSubosChangesNoGeneration{"Generation.WhatChangesInTheSubosChangesNoGeneration", tag{"area:subos"}, clause{"ROOT-GEN-IMMUTABLE"}, [] {
    Box box("generation-frozen");
    const auto headers = box.package("glib") / "include/glib-2.0";
    tk::write_file(headers / "glib.h", "glib");
    fs::create_directories(box.dir / "usr/include");
    fs::create_directory_symlink(headers, box.dir / "usr/include/glib-2.0");
    tk::write_file(box.dir / "usr/share/factory/etc/skel/.profile", "a hidden file of the system");
    tk::write_file(box.dir / "usr/share/tool/run.sh", "#!/bin/sh\n");
    expect(mcpplibs::os::fs::set_executable(box.dir / "usr/share/tool/run.sh", true).has_value());
    tk::write_file(box.dir / "etc/ssl/ca.pem", "certificates");
    expect(eq(box.change("one"), 1));

    tk::write_file(box.dir / "usr/share/factory/etc/os-release", "VERSION=2\n");
    fs::remove(box.dir / "usr/include/glib-2.0");
    expect(eq(box.change("two"), 2));
    const auto usr = [&](int k) { return rf::view_dir(box.dir, k) / "usr"; };
    expect(eq(tk::read_file(usr(1) / "share/factory/etc/os-release"), "VERSION=1\n"));
    expect(eq(tk::read_file(usr(2) / "share/factory/etc/os-release"), "VERSION=2\n"));
    expect(eq(tk::read_file(usr(1) / "include/glib-2.0/glib.h"), "glib"));
    expect(!fs::exists(fs::symlink_status(usr(2) / "include/glib-2.0")));
    expect(eq(tk::read_file(usr(1) / "share/factory/etc/skel/.profile"), "a hidden file of the system"));
    expect(eq(tk::read_file(usr(1) / "share/factory/etc/ssl/ca.pem"), "certificates"));
    for (const int k : {1, 2})
        for (const auto part : std::views::split(*rf::records_of(box.dir, k), '\n')) {
            const std::string_view line(part.begin(), part.end());
            const auto target = line.substr(std::min(line.size(), line.find('\t') + 1));
            expect(!target.starts_with((box.dir / "usr").generic_string()) && !target.starts_with((box.dir / "etc").generic_string())) << line;
        }
    // A package's headers are a link as they were, no mount for each.
    expect(fs::is_symlink(fs::symlink_status(usr(1) / "include/glib-2.0")));

    // /etc is read by way of /usr: a system that runs reads what it was started with.
    const auto etc = box.dir / "rootfs/etc";
    expect(eq(fs::read_symlink(etc / "os-release").generic_string(), "/usr/share/factory/etc/os-release"));
    expect(eq(fs::read_symlink(etc / "ssl/ca.pem").generic_string(), "/usr/share/factory/etc/ssl/ca.pem"));
}};

UTest Generation__TheLinksOfEtcThatEarlierProgramsWroteAreLedToUsr{"Generation.TheLinksOfEtcThatEarlierProgramsWroteAreLedToUsr", tag{"area:subos"}, clause{"ROOT-GEN-IMMUTABLE"}, [] {
    Box box("generation-etc");
    const auto etc = box.dir / "rootfs/etc";
    fs::create_directories(etc / "ssl");
    tk::write_file(box.dir / "etc/ssl/ca.pem", "certificates");
    const auto factory = box.dir / "root/usr/share/factory/etc";
    fs::create_symlink(factory / "os-release", etc / "os-release");
    fs::create_symlink(box.dir / "etc/ssl/ca.pem", etc / "ssl/ca.pem");
    fs::create_symlink(factory / "hosts", etc / "motd");          // a person's: it leads elsewhere than its name says
    tk::write_file(etc / "hostname", "mine\n");
    tk::write_file(box.dir / "usr/share/factory/etc/hostname", "factory\n");
    tk::write_file(box.dir / "usr/share/factory/etc/gone.conf", "of a package that leaves");
    expect(eq(box.change("one"), 1));
    expect(eq(fs::read_symlink(etc / "os-release").generic_string(), "/usr/share/factory/etc/os-release"));
    expect(eq(fs::read_symlink(etc / "ssl/ca.pem").generic_string(), "/usr/share/factory/etc/ssl/ca.pem"));
    expect(eq(fs::read_symlink(etc / "motd"), factory / "hosts"));
    expect(eq(tk::read_file(etc / "hostname"), "mine\n"));
    expect(fs::is_symlink(fs::symlink_status(etc / "gone.conf")));
    fs::remove(box.dir / "usr/share/factory/etc/gone.conf");
    expect(eq(box.change("two"), 2));
    expect(!fs::exists(fs::symlink_status(etc / "gone.conf"))) << "a link to a file no generation in effect has";
}};

UTest Generation__OneThatWasMadeFromAnotherIsRefusedWithBothNumbers{"Generation.OneThatWasMadeFromAnotherIsRefusedWithBothNumbers", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-moved");
    expect(eq(box.change("one"), 1));
    box.packages.push_back("two");
    const auto first = box.prepare();
    box.packages.back() = "three";
    const auto second = box.prepare();
    expect(eq(first.number, 2));
    expect(eq(second.number, 3));
    expect(sv::take(box.dir, first.number, first.base).has_value());
    const auto late = sv::take(box.dir, second.number, second.base);
    expect(fatal(!late.has_value()));
    expect(late.error().why == Why::Moved);
    expect(eq(late.error().expected, 1));
    expect(eq(late.error().current, 2));
    expect(eq(rf::current(box.dir), std::optional{2}));
    expect(sv::take(box.dir, 9, 2).error().why == Why::Absent);
}};

UTest Generation__TheOneBeforeIsTheOneItWasMadeFrom{"Generation.TheOneBeforeIsTheOneItWasMadeFrom", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-previous");
    expect(eq(box.change("one"), 1));
    expect(eq(box.change("two"), 2));
    expect(eq(sv::generations_of(box.dir).previous, 1));
    expect(sv::take(box.dir, 1, 2).has_value());                  // back, and there is nothing before it
    expect(eq(sv::generations_of(box.dir).previous, 0));
    box.packages = {"one", "three"};
    const auto made = box.prepare();
    expect(eq(made.number, 3));
    expect(eq(made.base, 1));
    expect(sv::take(box.dir, 3, 1).has_value());
    const auto all = sv::generations_of(box.dir);
    expect(eq(all.current, 3));
    expect(eq(all.previous, 1));                                  // not 2, the next lower number
    expect(eq(disagreement(box.dir), ""));
}};

UTest Generation__ANumberAnEarlierProgramTookHasNoneOfThePreparedFacts{"Generation.ANumberAnEarlierProgramTookHasNoneOfThePreparedFacts", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-taken-number");
    expect(eq(box.change("one"), 1));
    box.packages.push_back("two");
    expect(eq(box.prepare().number, 2));
    // An earlier program sees 1 alone, and makes its next: a view with no facts beside it.
    const auto gen = box.dir / "root.gen";
    fs::copy(gen / "1", gen / "2", fs::copy_options::recursive | fs::copy_options::copy_symlinks);
    auto manifest = json::parse(tk::read_file(gen / "1/generation.json"));
    manifest["number"] = 2;
    manifest["reason"] = "workspace change of an earlier program";
    tk::write_file(gen / "2/generation.json", manifest.dump(2) + "\n");
    fs::remove(box.dir / "root");
    fs::create_directory_symlink("root.gen/2", box.dir / "root");
    expect(!sv::facts_of(box.dir, 2).has_value());
    expect(!sv::selection_of(box.dir, 2).has_value());
    expect(sv::take(box.dir, 2, 1).error().why == Why::Moved);
    // The next change is of a number neither has.
    expect(eq(box.prepare().number, 3));
}};

UTest Generation__WhatIsKeptIsNotCollectedAndWhatIsInEffectIsNotDropped{"Generation.WhatIsKeptIsNotCollectedAndWhatIsInEffectIsNotDropped", tag{"area:subos"}, clause{"ROOT-GEN-PREPARED"}, [] {
    Box box("generation-kept");
    for (int i = 1; i <= 8; ++i) {
        tk::write_file(box.dir / "usr/share/factory/etc/os-release", std::format("VERSION={}\n", i));
        expect(eq(box.change(std::format("p{}", i)), i));
    }
    expect(sv::keep(box.dir, 1, true).has_value());
    expect(eq(sv::collect(box.dir), std::vector{2}));
    expect(eq(rf::generations(box.dir), std::vector{1, 3, 4, 5, 6, 7, 8}));
    expect(!fs::exists(box.dir / "content/2.json"));
    expect(!fs::exists(box.dir / "root.gen/.2"));
    std::size_t kept_files = 0;
    for (const auto& e : fs::directory_iterator(box.dir / "root.gen/.files")) kept_files += e.is_regular_file();
    expect(eq(kept_files, 7u));                                   // one os-release each
    expect(sv::drop(box.dir, 1).error().why == Why::Kept);
    expect(sv::drop(box.dir, 8).error().why == Why::InEffect);
    expect(sv::keep(box.dir, 1, false).has_value());
    expect(sv::drop(box.dir, 1).has_value());
    expect(sv::drop(box.dir, 1).error().why == Why::Absent);

    box.packages.push_back("tried");
    const auto made = box.prepare();
    expect(sv::drop(box.dir, made.number).has_value());
    expect(rf::prepared(box.dir).empty());
    expect(eq(disagreement(box.dir), ""));
}};

UTest Generation__TheSubosOwnFilesAreThoseOfTheGenerationInEffect{"Generation.TheSubosOwnFilesAreThoseOfTheGenerationInEffect", tag{"area:subos"}, clause{"ROOT-GEN-IMMUTABLE"}, [] {
    Box box("generation-own");
    const auto release = box.dir / "usr/share/factory/etc/os-release";
    const auto headers = box.dir / "usr/include/two";
    expect(sv::begin_change(box.dir).has_value());
    expect(eq(box.change("one"), 1));
    // A change that is prepared alone: they are the next one's, and are brought back.
    expect(sv::begin_change(box.dir).has_value());
    tk::write_file(release, "VERSION=2\n");
    fs::create_directories(headers.parent_path());
    fs::create_directory_symlink(box.package("two"), headers);
    tk::write_file(box.dir / "etc/two/two.conf", "of two");
    box.packages.push_back("two");
    const auto made = box.prepare();
    expect(sv::bring_back(box.dir).has_value());
    expect(eq(tk::read_file(release), "VERSION=1\n"));
    expect(!fs::exists(fs::symlink_status(headers)));
    expect(!fs::exists(box.dir / "etc/two"));
    // Taken, they are its own again; and an interrupted change after it leaves nothing.
    expect(sv::take(box.dir, made.number, made.base).has_value());
    expect(eq(tk::read_file(release), "VERSION=2\n"));
    expect(eq(fs::read_symlink(headers), box.package("two")));
    expect(eq(tk::read_file(box.dir / "etc/two/two.conf"), "of two"));
    expect(sv::begin_change(box.dir).has_value());
    tk::write_file(release, "VERSION=half");
    fs::remove(headers);
    expect(sv::begin_change(box.dir).has_value());
    expect(eq(tk::read_file(release), "VERSION=2\n"));
    expect(fs::is_symlink(fs::symlink_status(headers)));
    expect(sv::take(box.dir, 1, 2).has_value());
    expect(eq(tk::read_file(release), "VERSION=1\n"));
}};

UTest Generation__EndedAtAnyMomentTheSystemIsOneWholeGeneration{"Generation.EndedAtAnyMomentTheSystemIsOneWholeGeneration", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-GEN-ATOMIC"}, [] {
    if constexpr (!tk::is_posix || mcpplibs::os::is_openkal) skip("a program is ended here by a signal of the system");
    Box box("generation-ended");
    for (int k = 0; k < 7; ++k) (void)box.package(std::format("p{}", k));
    expect(eq(box.change("p0"), 1));
    std::mt19937 chance(20261231);
    std::set<int> seen;
    for (int round = 0; round < 60; ++round) {
        mcpplibs::os::process::spawn_options how;
        how.program = luban::platform::get_executable_path();
        how.env = {{"XTEST_GENERATIONS", box.home.dir().string()}};
        auto run = mcpplibs::os::process::process::spawn(how);
        expect(fatal(run.has_value()));
        // Ended at some moment of a change: the first of the round has been taken, and as much as two more take goes by.
        const auto before = rf::current(box.dir);
        const auto begun = std::chrono::steady_clock::now();
        const auto lasted = [&] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begun); };
        while (rf::current(box.dir) == before && lasted() < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::microseconds(500));
        std::this_thread::sleep_for(std::chrono::microseconds(chance() % std::clamp<std::int64_t>(2 * lasted().count(), 1'000, 200'000)));
        run->kill();
        const auto ended = run->wait();
        expect(fatal(ended.has_value()));
        expect(eq(disagreement(box.dir), "")) << "round " << round;
        expect(sv::settle(box.dir).has_value());
        seen.insert(rf::current(box.dir).value_or(0));
        // The next command goes on from it, and clears what was not whole.
        if (round % 10 == 9) {
            box.packages = {"p0", std::format("p{}", 1 + round / 10)};
            const auto made = box.prepare();
            const auto taken = sv::take(box.dir, made.number, made.base);
            expect(fatal(taken.has_value())) << taken.error().text;
            expect(eq(disagreement(box.dir), ""));
            std::error_code none;
            for (const auto& e : fs::directory_iterator(box.dir / "root.gen", none))
                expect(!e.path().filename().string().starts_with(".xlings-stage-")) << e.path().string();
        }
    }
    expect(gt(seen.size(), 10u)) << "the rounds were ended while changes were made";
}};
