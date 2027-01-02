# base

What two or more of the repositories of Luban OS use.

A part of [Luban OS](https://github.com/luban-os/luban), used by it, by [xlings](https://github.com/openxlings/xlings),
[xdesk](https://github.com/luban-os/xdesk) and [ohal](https://github.com/luban-os/ohal). C++23 modules, each named
`luban.*`, for Linux, macOS and Windows.

> **Status: in development.** A repository uses a package by its commit until base is in mcpp-index.

```toml
[dependencies]
luban.subos = { git = "https://github.com/luban-os/base.git", rev = "<commit>" }
```

| Package | What it holds |
|---|---|
| `specs/` | two specifications only Luban OS uses: `opensal` (a surface) and `openbus` (the bus) |
| [`subos`](modules/subos) | a system's root, its instance, declaration and policy, the start into a sandbox, disk images |
| [`platform`](modules/platform) | what a program asks of its system beyond `mcpplibs.os`, one unit per system |
| [`hostdoor`](modules/hostdoor), [`hostdoor-host`](modules/hostdoor-host) | the two ends of the host door, by which a system reaches its host |
| [`xbus`](modules/xbus) | the implementation of openbus, and its program |
| [`archive`](modules/archive), [`git`](modules/git), [`http`](modules/http), [`okelf`](modules/okelf), [`sha`](modules/sha) | archives, repositories, downloads, ELF files, digests |
| [`autostart`](modules/autostart) | a program the system starts for a person, at login or when the computer starts |
| [`climodel`](modules/climodel), [`diag`](modules/diag), [`guard`](modules/guard), [`i18n`](modules/i18n), [`term`](modules/term) | a command line, a problem told, a yes, words, a terminal's screen |
| [`journal`](modules/journal), [`telemetry`](modules/telemetry), [`runtime`](modules/runtime), [`testkit`](modules/testkit) | what happened, what a program says of itself, cancellation, what tests share |

## What it is not

- Not a place for what one repository uses: two or more have to.
- Not a part of anybody: nothing here imports what is xlings', Luban's, the desktop's or ohal's (`tools/lint.sh`).
- Not the home of openlifa's standards: `opensubos` and `opencaps` have repositories of their own.

## Documents

[Architecture](docs/architecture.md) | [openbus](specs/openbus) | [opensal](specs/opensal)

## Build and test

```bash
xlings install              # mcpp and mtest, as xlings.toml pins them
mcpp build --workspace
mtest run --set full        # `mcpp test --workspace` runs the same programs
```

## License

Apache-2.0. `modules/git` links libgit2 (GPL-2.0 with a linking exception), whose text goes with a program that links it.
