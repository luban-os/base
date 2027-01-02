import luban.testkit;
import std;
import luban.subos.caps;
import luban.subos.home_view;
import luban.subos.ports;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = luban::testkit::cap;
namespace tk = luban::testkit;
namespace fs = std::filesystem;

UTest SubosCaps__ProbeRequestsUserNamespaceAndPreservesBackendFailure{"SubosCaps.ProbeRequestsUserNamespaceAndPreservesBackendFailure", tag{"area:subos"}, except{mcpplibs::mtest::platform::windows}, [] {
    auto home = tk::Home::isolated("caps-probe");
    const auto backend = home.root() / "backend with spaces";
    tk::write_file(backend, R"SH(#!/bin/sh
if [ "$#" != 6 ] || [ "$1" != --unshare-user ] || [ "$2" != --ro-bind ] ||
   [ "$3" != / ] || [ "$4" != / ] || [ "$5" != -- ] || [ "$6" != /bin/true ]; then
    printf 'probe did not request its own user namespace\n' >&2
    exit 23
fi
)SH");
    fs::permissions(backend, fs::perms::owner_exec, fs::perm_options::add);
    luban::subos::caps::Backend candidate{.name = "bwrap", .bin = backend, .source = "fixture"};
    luban::subos::caps::probe_bwrap(candidate);
    expect(fatal(static_cast<bool>(candidate.usable))) << candidate.probe_output;
    expect(static_cast<bool>(candidate.probe_output.empty()));

    tk::write_file(backend, "#!/bin/sh\nprintf 'namespace denied by fixture\\n' >&2\nexit 1\n");
    luban::subos::caps::probe_bwrap(candidate);
    expect(!static_cast<bool>(candidate.usable));
    expect(ne(candidate.probe_output.find("namespace denied by fixture"), std::string::npos));
}};

UTest SubosCaps__PastaIsThePackagesAndNotTheMachines{"SubosCaps.PastaIsThePackagesAndNotTheMachines", tag{"area:subos"}, clause{"SUBOS-NAT-BY-THE-PACKAGE"}, only{mcpplibs::mtest::platform::linux}, [] {
    auto home = tk::Home::isolated("caps-pasta");
    const luban::subos::HomeView view{home.dir()};
    std::string why;
    // This machine may have one of its own.
    expect(!luban::subos::caps::locate_pasta(view, luban::subos::Ports{}, why).has_value());
    expect(ne(why.find("not installed"), std::string::npos)) << why;
    const auto payload = home.dir() / "data" / "xpkgs" / "xim-x-passt" / "1.0.0" / "bin" / "pasta";
    tk::write_file(payload, "#!/bin/sh\n");
    if (!fs::exists("/dev/net/tun")) skip("/dev/net/tun is missing");
    expect(luban::subos::caps::locate_pasta(view, luban::subos::Ports{}, why) == payload) << why;
}};
