export module luban.subos.backend;

import std;
export import luban.subos.backend.implementation;
import luban.subos.home_view;
import luban.subos.caps;
import luban.subos.policy;
import luban.subos.spec;

// Policy + host capabilities -> a sandbox (SubOS design part 3 §6.1-6.2).
//
//   intent::lower      the policy and the call, as backend-free decisions
//   select             which implementation runs it here (or why none can)
//   compile            the implementation's plan, with the policy's
//                      semantics kept here: what is Must refuses, what is
//                      Should degrades and says so
//   launch_argv        the command that starts it (empty for one that starts
//                      in-process)
//
// The spec is pure data, so isolation is testable without a sandbox; the
// golden (INTENT-EQ) pins it.
export namespace luban::subos::backend {

// Every implementation, in the order the selector prefers them.
std::span<const Implementation> implementations();
const Implementation* find(sp::Backend backend);

std::expected<sp::SandboxSpec, sp::Refusal> compile(const luban::subos::policy::Policy& policy,
                                                    const HomeView& home, const Caps& caps,
                                                    const sp::Request& request);

// The package of the index that gives what a compilation lacked, refused or degraded, where one does and this machine has
// not got it: whoever may install it asks again with it.
std::optional<std::string> package_that_gives(std::span<const luban::subos::spec::Unmet> lacking);

// The command that starts `s`. Landlock and the home redirect have no view to
// start a program in: their argv is `s.argv` run as `self` (this binary) --
// Landlock's fences itself before it starts anything. Empty for fake.
std::vector<std::string> launch_argv(const sp::SandboxSpec& s, const std::string& self = {});

}  // namespace luban::subos::backend
