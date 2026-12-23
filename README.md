# base

Luban OS's base: what two or more of [xlings](https://github.com/openxlings/xlings),
[Luban](https://github.com/luban-os/luban), [xdesk](https://github.com/luban-os/xdesk) and
[ohal](https://github.com/luban-os/ohal) use. C++23 modules, Linux, macOS and Windows; every module
begins with `luban.` (a specification keeps its own name).

| Directory | What |
|---|---|
| `specs/` | the specifications only Luban OS uses: `opensal` (a surface) and `openbus` (the bus), which go to openlifa once stable. `opensubos` (an environment) and `opencaps` (capabilities), the interfaces between xlings and Luban, are openlifa's (`openlifa/opensubos`, `openlifa/opencaps`) |
| `subos/` | opensubos' implementation, `luban.subos`: an instance's places, declaration, policy and identity; a system root's format; the sandbox's description, network and tools; the one start into a sandbox (`luban.subos.confine`) and the confined worker; sessions; images and the carriers that run a root where the host has no Linux kernel |
| `platform/` | `luban.platform`: what a program asks of its system beyond `mcpplibs.os` (files, processes and streams, isolation, networks), one unit per system chosen by the manifest |
| `hostdoor/` | the host door's two ends: `client/` (`luban.hostdoor`) and `host/` (`luban.hostdoor.host`) |
| `services/` | `xbus`, openbus' implementation (`luban.xbus.*`) and its program |
| `libs/` | libraries that know no SubOS, package or machine: `sha`, `okelf`, `http`, `git` (a repository read without a git on the machine), `runtime` (cancellation), `guard`, `climodel`, `journal`, `i18n`, `diag`, `term`, `telemetry`, and `testkit` (the tests' support) |

Admission: two or more of the repositories above use it, and it knows neither "package",
"machine" nor a desktop's policy. Nothing here imports `xlings.*` or what is Luban's, the
desktop's or ohal's (`tools/lint.sh`).

## Build and test

```bash
xlings install              # mcpp and mtest, as .xlings.json pins them
mcpp build --workspace      # every package
mtest run --set full        # every case; `mcpp test --workspace` runs the same programs
mcpp test -p xbus --target x86_64-openkal    # as an ok image, the same bytes on every system
```

A repository uses a package by git and commit until base is released to mcpp-index:

```toml
[dependencies]
luban.subos = { git = "https://github.com/luban-os/base.git", rev = "<commit>" }
```

## License

Apache-2.0. `libs/git` links libgit2, which is GPL-2.0 with a linking exception: a program that links it keeps its
own terms and carries libgit2's text beside it.
