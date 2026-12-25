export module luban.subos.backend.linux_bwrap;

import std;
import luban.subos.backend.implementation;

// bwrap: mount, pid, ipc and uts namespaces (and net, user when asked) --
// the kernel's boundary. `fake` plans the same view and starts nothing: the
// tests' way to see a full plan on any host.
export namespace luban::subos::backend::backends {
Implementation linux_bwrap();
Implementation fake();
}
