export module luban.subos.backend.openkal;

import std;
import luban.subos.backend.implementation;

// openkal: a start that openkal itself holds to its places, off the programs outside and off the
// network (luban.subos.confine), with no program of the system taking part (design
// 2026-12-30-host-independence D312). The first that is asked, and the one row of every system: where
// openkal claims it, it is there.
export namespace luban::subos::backend::backends {
Implementation openkal();
}
