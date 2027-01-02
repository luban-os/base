export module luban.subos.backend.agreed;

import std;
import luban.subos.backend.implementation;

// A start that nothing holds: the program is told by its environment what is its own -- HOME or
// USERPROFILE, the XDG directories, a directory for what is temporary, the commands of the
// environment -- and keeps to it or not. One form on every system, and said to be what it is.
export namespace luban::subos::backend::backends {
Implementation agreed();
}
