# luban.journal

Events written down, one JSON object a line, in a file that turns over by size: what was destroyed, what an environment did,
how long a slow phase took.

```cpp
import luban.journal;

namespace journal = luban::journal;
journal::append(file, {.kind = journal::Kind::Ops, .fields = {{"what", "installed"}, {"package", name}}});
auto lines = journal::read(file);    // oldest first, the files it turned over among them
```

| Part | What it holds |
|---|---|
| `append`, `append_checked` | one event; the first never fails its caller, the second says whether it is stored |
| `read` | every line that parses |
| `luban::journal::ops` | one operation of a program in one file, with every process it started and how long each phase took |
| `luban::journal::destructive` | what was removed or overwritten, by whom, and how it was confirmed |
| `trace`, `Timed` | a line for whoever looks for a fault; a phase that takes long is told |
| `looks_secret`, `redact_env` | names in place of values that may be secret |

- It decides nothing about what is worth an event.

`tests/unit/test_guard_observe.cpp` tests it.
