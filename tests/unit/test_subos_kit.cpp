// The light environment's kit (design 2026-12-11 §5.8): an environment's intent prepared into a
// specification on a host with a kernel boundary, refused with its way out on one without.
import luban.testkit;
import std;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.spec;
import luban.subos.kit;
import luban.subos.boundary;
import luban.subos.policy;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace sp = luban::subos::spec;
namespace kit = luban::subos::kit;

namespace {

bool has_(const sp::SandboxSpec& s, sp::MountKind kind, const fs::path& src, const fs::path& dst) {
    return std::ranges::any_of(s.mounts, [&](const sp::MountOp& m) {
        return m.kind == kind && m.src == src.generic_string() && m.dst == dst.generic_string();
    });
}

}  // namespace

UTest SubosKit__AnEnvironmentIsHeldToItsIntent{"SubosKit.AnEnvironmentIsHeldToItsIntent", tag{"area:subos"}, clause{"KIT-ENVIRONMENT"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("kit-environment");
    const auto project = home.root() / "project";
    const auto sdk = home.root() / "sdk";
    fs::create_directories(project);
    fs::create_directories(sdk);
    const luban::subos::HomeView view{.home = home.dir()};
    luban::subos::caps::Caps caps{.platform = "linux"};
    caps.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture", .usable = true};
    const kit::Environment environment{.name = "project", .state = project / ".xlings" / "isolation",
                                       .intent = {.net = luban::subos::policy::Net::None,
                                                  .mounts = {{.src = project.generic_string(), .rw = true, .mode_given = true},
                                                             {.src = sdk.generic_string(), .rw = false, .mode_given = true}},
                                                  .keep = {project / ".xlings"}}};
    fs::create_directories(project / ".xlings");
    auto prepared = kit::prepare(environment, view, caps, {"make", "all"}, project.generic_string(),
                                 {{"PATH", "/usr/bin"}, {"PROJECT_VAR", "1"}});
    expect(fatal(static_cast<bool>(prepared))) << (prepared ? std::string() : prepared.error().missing.front().reason);
    const auto& s = prepared->spec;
    expect(s.backend == sp::Backend::Bwrap);
    expect(has_(s, sp::MountKind::RoBind, home.dir(), home.dir())) << "the home, read-only";
    expect(has_(s, sp::MountKind::Bind, project, project)) << "what it writes";
    expect(has_(s, sp::MountKind::RoBind, sdk, sdk)) << "what it reads";
    expect(has_(s, sp::MountKind::RoBind, project / ".xlings", project / ".xlings")) << "its state, kept";
    expect(has_(s, sp::MountKind::Bind, environment.state / "home", "/home")) << "a home of its own";
    expect(static_cast<bool>(s.unshare_net)) << "no network declared";
    expect(eq(s.cwd.generic_string(), project.generic_string()));
    expect(eq(s.argv, std::vector<std::string>{"make", "all"}));
    // The caller's variables, the environment named.
    expect(eq(prepared->env.at("PROJECT_VAR"), "1"));
    expect(eq(prepared->env.at(std::string(sp::kEnvironmentVariable)), "project"));
    expect(eq(kit::inside(prepared->env).value_or(""), "project"));
    expect(!static_cast<bool>(kit::inside({{"PATH", "/usr/bin"}})));
    expect(eq(prepared->argv.front(), "/usr/bin/bwrap"));
    expect(fs::exists(environment.state / "etc" / "passwd"));
}};

UTest SubosKit__AnEnvironmentNothingHereCanHoldIsRefused{"SubosKit.AnEnvironmentNothingHereCanHoldIsRefused", tag{"area:subos"}, clause{"KIT-ENVIRONMENT"}, [] {
    auto home = tk::Home::isolated("kit-refused");
    const luban::subos::HomeView view{.home = home.dir()};
    const kit::Environment environment{.name = "e", .state = home.root() / "state"};
    // Nothing that holds a program: what an administrator does once.
    luban::subos::caps::Caps none{.platform = "linux"};
    auto missing = kit::prepare(environment, view, none, {"true"}, {}, {});
    expect(fatal(!static_cast<bool>(missing)));
    expect(eq(missing.error().missing.front().fix, "xlings self doctor --isolation --fix"));
    // A bwrap that cannot make a sandbox: the repair.
    luban::subos::caps::Caps broken{.platform = "linux"};
    broken.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture",
                                               .usable = false, .probe_output = "setting up uid map: denied\n"};
    auto unusable = kit::prepare(environment, view, broken, {"true"}, {}, {});
    expect(fatal(!static_cast<bool>(unusable)));
    expect(ne(unusable.error().missing.front().reason.find("setting up uid map: denied"), std::string::npos));
    // A system with no kernel boundary for it: never a redirect in its place.
    luban::subos::caps::Caps mac{.platform = "macos"};
    auto redirect = kit::prepare(environment, view, mac, {"true"}, {}, {});
    expect(fatal(!static_cast<bool>(redirect)));
    expect(ne(redirect.error().missing.front().reason.find("kernel boundary"), std::string::npos));
}};

UTest SubosKit__AGrantIsHeldToThePresetsLimit{"SubosKit.AGrantIsHeldToThePresetsLimit", tag{"area:subos"}, clause{"KIT-ENVIRONMENT"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("kit-grants");
    const luban::subos::HomeView view{.home = home.dir()};
    luban::subos::caps::Caps caps{.platform = "linux"};
    caps.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture", .usable = true};
    using luban::subos::policy::Preset;
    // A grant within the preset's limit opens exactly its capability: the host's GPU nodes, as the door gave them.
    kit::Environment environment{.name = "gpu", .state = home.root() / "state",
                                 .intent = {.preset = Preset::Dev, .grants = {"gpu"},
                                            .gpu_nodes = {"/dev/dri/renderD128"}}};
    auto prepared = kit::prepare(environment, view, caps, {"true"}, {}, {});
    expect(fatal(static_cast<bool>(prepared))) << (prepared ? std::string() : prepared.error().missing.front().reason);
    expect(has_(prepared->spec, sp::MountKind::DevBind, "/dev/dri/renderD128", "/dev/dri/renderD128")) << "the granted node";
    // The locked preset allows no grant: the start is refused, naming the grant and the way to look.
    environment.intent.preset = Preset::Locked;
    auto refused = kit::prepare(environment, view, caps, {"true"}, {}, {});
    expect(fatal(!static_cast<bool>(refused)));
    expect(eq(refused.error().missing.front().dimension, "grant"));
    expect(ne(refused.error().missing.front().reason.find("gpu"), std::string::npos));
    expect(eq(refused.error().missing.front().fix, "xlings subos info"));
}};

UTest SubosBoundary__ARunningOneIsHeldAgainstWhatIsAskedFor{"SubosBoundary.ARunningOneIsHeldAgainstWhatIsAskedFor", tag{"area:subos"}, clause{"SUBOS-BOUNDARY-DIFFERENCES"}, [] {
    namespace bd = luban::subos::boundary;
    using Kind = sp::MountKind;
    const std::array<fs::path, 1> tools{"/h/data/xpkgs"};
    const sp::SandboxSpec base{.backend = sp::Backend::Openkal,
                               .mounts = {{Kind::RoBind, "/usr", "/usr"}, {Kind::RoBind, "/h/data/xpkgs/git/2.1", "/opt/git"}, {Kind::Bind, "/h/me", "/home/me"},
                                          {Kind::Tmpfs, "", "/home/me/.ssh"}},
                               .unshare_pid = true, .unshare_net = true, .disable_userns = true, .clear_env = true};
    const auto held = [&](const auto& change_running, const auto& change_asked) {
        auto running = base, asked = base;
        change_running(running); change_asked(asked);
        return bd::differences(running.describe(), asked.describe(), tools);
    };
    const auto same = [](sp::SandboxSpec&) {};
    // One thing is otherwise, and whether the running one is the weaker for it.
    const auto one = [&](std::string_view what, bool weaker, const auto& running, const auto& asked) {
        const auto found = held(running, asked);
        expect(fatal(eq(found.size(), std::size_t{1}))) << what;
        expect(eq(found[0].what, what) && eq(found[0].weaker, weaker)) << what << ": " << found[0].running << " / " << found[0].asked;
        return found[0];
    };
    expect(held(same, same).empty());
    expect(held(same, [](auto& s) { s.argv = {"/bin/sh"}; s.env = {{"A", "1"}}; s.cwd = "/x"; s.degraded = {{"audio", "", ""}}; }).empty()) << "what each call has its own of";

    // Another version of a tool, as after an update: said, and no weaker. The same of any other path of the host is.
    const auto newer = one("mount", false, same, [](auto& s) { s.mounts[1].src = "/h/data/xpkgs/git/2.2"; });
    expect(eq(newer.running, "ro-bind /h/data/xpkgs/git/2.1 at /opt/git") && eq(newer.asked, "ro-bind /h/data/xpkgs/git/2.2 at /opt/git"));
    one("mount", true, [](auto& s) { s.mounts[1].src = "/h/data/xpkgs-of-others"; }, same);
    // What the settings no longer give is still given, or given to be written; the other way round it gives less.
    one("mount", true, same, [](auto& s) { s.mounts.erase(s.mounts.begin() + 2); });
    one("mount", true, same, [](auto& s) { s.mounts[2].kind = Kind::RoBind; });
    one("mount", false, [](auto& s) { s.mounts[2].kind = Kind::RoBind; }, same);
    one("mount", false, same, [](auto& s) { s.mounts.push_back({Kind::Bind, "/srv", "/srv"}); });
    // What hides a place.
    one("mount", true, [](auto& s) { s.mounts.pop_back(); }, same);
    one("mount", false, same, [](auto& s) { s.mounts.pop_back(); });
    one("mounts", true, [](auto& s) { std::swap(s.mounts[2], s.mounts[3]); }, same);

    one("network", true, [](auto& s) { s.unshare_net = false; }, same);
    one("network", false, same, [](auto& s) { s.unshare_net = false; });
    one("network", true, [](auto& s) { s.net_nat = true; s.publish = {"8080:80"}; }, [](auto& s) { s.net_nat = true; });
    one("boundary", true, [](auto& s) { s.backend = sp::Backend::Landlock; }, same);
    one("boundary", false, [](auto& s) { s.backend = sp::Backend::Bwrap; }, same);
    const auto fence = [](std::vector<fs::path> dirs) { return [dirs](auto& s) { s.backend = sp::Backend::Landlock; s.landlock_rw = dirs; }; };
    one("landlock_rw", true, fence({"/a", "/b"}), fence({"/a"}));
    one("landlock_rw", false, fence({"/a"}), fence({"/a", "/b"}));
    one("unshare.user", true, same, [](auto& s) { s.unshare_user = true; });
    one("disable_userns", true, [](auto& s) { s.disable_userns = false; }, same);
    one("disable_userns", false, same, [](auto& s) { s.disable_userns = false; });
    one("hostname", false, same, [](auto& s) { s.hostname = "other"; });

    // What is not known here is not taken for as strong: a word of a later release, a record without a description.
    auto later = base.describe();
    later["sealed"] = true;
    expect(bd::differences(base.describe(), later)[0].weaker && bd::differences(later, base.describe())[0].weaker);
    expect(eq(bd::differences({}, base.describe())[0].what, "isolation") && bd::differences({}, base.describe())[0].weaker);
}};

UTest SubosBoundary__OneOfThreeWordsWhateverHoldsIt{"SubosBoundary.OneOfThreeWordsWhateverHoldsIt", tag{"area:subos"}, clause{"SUBOS-BOUNDARY-SAID"}, [] {
    namespace bd = luban::subos::boundary;
    const auto said = [](sp::SandboxSpec s) { return bd::to_json(bd::of(s)); };
    using List = std::vector<std::string>;
    // Files and programs held by the kernel: `kernel`, the network with them when it was asked.
    auto whole = said({.backend = sp::Backend::Bwrap, .unshare_pid = true});
    expect(eq(whole["boundary"].get<std::string>(), "kernel"));
    expect(eq(whole["held"].get<List>(), List{"files", "programs"}));
    expect(eq(said({.backend = sp::Backend::Bwrap, .unshare_pid = true, .unshare_net = true})["held"].get<List>(),
              List{"files", "programs", "network"}));
    // A fence for writes is not one for reading: the weaker word, with what is held beside it.
    auto fence = said({.backend = sp::Backend::Landlock, .degraded = {{"net", "no network namespace here", "xlings self doctor --isolation"}}});
    expect(eq(fence["boundary"].get<std::string>(), "agreed"));
    expect(eq(fence["held"].get<List>(), List{"writes"}));
    expect(eq(fence["otherwise"][0]["dimension"].get<std::string>(), "net"));
    expect(eq(fence["otherwise"][0]["fix"].get<std::string>(), "xlings self doctor --isolation"));
    for (const auto view : {sp::Backend::Proot, sp::Backend::HomeRedirect, sp::Backend::Fake})
        expect(eq(said({.backend = view})["boundary"].get<std::string>(), "agreed")) << sp::to_string(view);
    expect(eq(bd::to_json(bd::separate())["boundary"].get<std::string>(), "separate"));
    expect(bd::to_json(bd::agreed())["otherwise"].empty());
    expect(eq(bd::to_json(bd::agreed("why", "how"))["otherwise"][0]["reason"].get<std::string>(), "why"));

    // What a host can hold, before there is an environment on it.
    luban::subos::caps::Caps caps{.platform = "linux"};
    expect(bd::best(caps).boundary == bd::Boundary::Agreed && bd::best(caps).by_kernel.empty());
    caps.landlock_abi = 4;
    expect(eq(bd::best(caps).by_kernel, List{"writes"}));
    caps.bwrap = luban::subos::caps::Backend{.name = "bwrap", .bin = "/usr/bin/bwrap", .source = "fixture", .usable = false};
    expect(bd::best(caps).boundary == bd::Boundary::Agreed) << "a bwrap that cannot start holds nothing";
    caps.bwrap->usable = true;
    expect(bd::best(caps).boundary == bd::Boundary::Kernel);
}};
