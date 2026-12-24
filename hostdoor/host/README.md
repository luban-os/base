# luban.hostdoor.host

The provider of the host door on Linux, macOS and Windows: who a program runs as, owners, whether a person can be asked,
administrator rights, and the device nodes an environment is given.

```cpp
import luban.hostdoor.host;

auto provider = luban::hostdoor::host::provider();    // `luban::hostdoor::Provider`; a caller may add verbs of its own
```

| In `src/` | What it holds |
|---|---|
| `host.cppm`, `provider.cpp` | the verbs, the same on every system |
| `posix.cpp`, `windows.cpp` | what a system answers; `mcpp.toml` chooses the unit |
| `none.cpp` | an ok image, which has no host of its own and asks a program that has |

- A verb a system cannot answer is declined with the reason, never left to fail.

`tests/unit/test_hostdoor_host.cpp` and `test_identity.cpp` test it.
