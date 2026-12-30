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
