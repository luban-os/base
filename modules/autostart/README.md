# luban.autostart

A program the system starts for a person, at login or when the computer starts. An entry is files: nothing is started to
make, read or remove one, and no administrator is asked.

```cpp
import luban.autostart;

namespace start = luban::autostart;
const auto system = start::here();
auto added = start::add(system, {.name = "xlings", .title = "SubOSes", .command = {"/home/me/.xlings/bin/xlings", "subos", "__autostart"}, .when = start::When::Boot});
if (!added) return refuse(added.error().why, added.error().instead);
if (!added->then.empty()) run(added->then);    // what files alone do not do
```

| System | At login | When the computer starts |
|---|---|---|
| Linux with systemd | a unit of the person's, in `~/.config/systemd/user` | the same unit, and `loginctl enable-linger`, which `then` names where it is not in effect |
| macOS | a property list in `~/Library/LaunchAgents` | refused: it takes an administrator |
| Windows | a file in the person's Startup folder | refused: it takes an administrator |
| another Linux, a container | refused, with a line for `crontab` | the same |

- What the program leaves running goes on when it ends; a unit of systemd stays in effect, and ends that with itself.
  What it starts may have control groups of its own beneath the unit's.
- `remove` takes the entry away and nothing else: `loginctl enable-linger` stays in effect, for another program may need
  it, and `loginctl disable-linger` ends it.
- `find` tells the command an entry has and whether it takes effect, and why not where it does not. A program that was
  moved is seen by it.
- A file of that name that this module did not write is somebody's own: it is neither replaced nor removed.
- A program that is started so has the environment of the system's own manager, which is not the one of a shell.

`tests/unit/test_autostart.cpp` tests it: every system's entry is made and read on any.
