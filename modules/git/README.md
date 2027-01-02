# luban.git

Repositories read from where they are published and put on disk, without a git on the machine. libgit2 does the protocol,
over the connections every other transfer of base uses: one proxy, one set of trusted roots, bounds on every wait.

```cpp
import luban.git;

auto cloned = luban::git::clone({.url = "https://example.org/index.git", .at = "main"}, directory);
if (!cloned) return refuse(cloned.error().message);    // error().kind: whose fault it was
```

| Function | What it holds |
|---|---|
| `clone`, `update` | a repository in a directory, and brought to what is published |
| `default_branch`, `branch_tip` | what a remote says, with nothing kept |
| `head_commit`, `origin_url`, `uses_lfs` | what a directory holds |

- The machine's git configuration applies where git would read it: the files of the system and of the person, the ones
  GIT_CONFIG_GLOBAL and GIT_CONFIG_SYSTEM name in their place, and the pairs of GIT_CONFIG_COUNT before all of them.
  `url.<base>.insteadOf`, `http.proxy` and `http.sslCAInfo` are used. Nothing but the clone's own is written.
- No ssh, no login and no LFS: `Failure` says which of them a call met, and the machine's git does it.
- libgit2 is GPL-2.0 with a linking exception: a program that links it keeps its own terms and carries that text.

`tests/unit/test_git.cpp` tests it.
