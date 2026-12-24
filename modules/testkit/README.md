# luban.testkit

What the tests of xlings and of Luban OS' repositories share. Tests link it, programs never do.

```cpp
import luban.testkit;

auto home = luban::testkit::Home::isolated("case");    // an empty home of xlings, gone with the case
```

| Module | What it holds |
|---|---|
| `luban.testkit` | homes of a case's own, programs run with an environment the case chose, and `cap`: what a case needs of the machine, as mtest has it |
| `luban.testkit.fixture` | a small HTTP server on this machine, in place of a mirror |
| `luban.testkit.index_fixture` | an index of packages for a case |
| `luban.testkit.sys` | the calls on a system that only tests make, one unit for each |

- No case writes to a person's home.
- Cases, expectations and the runner are mcpplibs.mtest's.

`tests/unit/test_testkit.cpp` and `test_support_fixture.cpp` test it.
