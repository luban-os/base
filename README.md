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

| Directory | What it holds |
|---|---|
| `specs/` | two specifications only Luban OS uses: `opensal` (a surface) and `openbus` (the bus) |
| `subos/` | `luban.subos`: a system's root, its instance, declaration and policy, the start into a sandbox, images and carriers |
| `platform/` | `luban.platform`: what a program asks of its system beyond `mcpplibs.os`, one unit per system |
| `hostdoor/` | the two ends of the host door, by which a system reaches its host |
| `services/` | `xbus`: the implementation of openbus, and its program |
| `libs/` | libraries that know no system, package or machine, and `testkit` for the tests |

## What it is not

- Not a place for what one repository uses: two or more have to.
- Not a part of anybody: nothing here imports what is xlings', Luban's, the desktop's or ohal's (`tools/lint.sh`).
- Not the home of openlifa's standards: `opensubos` and `opencaps` have repositories of their own.

## Documents

[Architecture](docs/architecture.md) | [openbus](specs/openbus) | [opensal](specs/opensal)

## Build and test

```bash
xlings install              # mcpp and mtest, as .xlings.json pins them
mcpp build --workspace
mtest run --set full        # `mcpp test --workspace` runs the same programs
```

## License

Apache-2.0. `libs/git` links libgit2 (GPL-2.0 with a linking exception), whose text goes with a program that links it.
