export module luban.subos.backend.linux_bwrap;

import std;
import luban.subos.backend.implementation;
import luban.subos.spec;

// bwrap: mount, pid, ipc and uts namespaces (and net, user when asked) --
// the kernel's boundary. `fake` plans the same view and starts nothing: the
// tests' way to see a full plan on any host.
export namespace luban::subos::backend::backends {
Implementation linux_bwrap();
// The view, the processes and the environment of a name space of the program's own, for whoever makes it.
Implementation namespaces(luban::subos::spec::Backend backend, std::string_view name);
Implementation fake();
}
