export module luban.subos.backend.linux_proot;

import std;
import luban.subos.backend.implementation;

// proot: a ptrace view of the host with binds -- no namespaces, so a view,
// never a boundary; it says so, dimension by dimension.
export namespace luban::subos::backend::backends {
Implementation linux_proot();
}
