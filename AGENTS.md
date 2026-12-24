# AGENTS.md

`luban-os/base` is what two or more of xlings, Luban, xdesk and ohal use (README.md). Its design is
xlings' `.agents/docs/2026-12-11-ecosystem-unified-design.md` (supplement three: the split) and
`2026-12-12-luban-repos-and-desktop-design.md` §3 (what belongs here).

## Rules

- **Placed and named by role**: `specs/`, `subos/`, `platform/`, `hostdoor/`, `services/`, `libs/`;
  a package's name is its modules' root (`luban.subos`), declared by full identity in a manifest.
- **A package has a `README.md`** of at most 50 lines beside its manifest (`tools/lint.sh`, layout); a program lies in
  the package of its library.
- **One direction**: base imports the standard library, mcpp-index's libraries and itself; never
  `xlings.*`, Luban's, the desktop's or ohal's modules (`tools/lint.sh`, layers).
- **System headers and calls** are read in binding units only (`platform/src`, a package's unit
  for one target, a service's backends, `libs/testkit/src/sys`); no preprocessor branch elsewhere:
  `if constexpr` over `mcpplibs.os`' constants, a target's own unit chosen by its manifest. An ok
  image has one backend, over openkal, for every system.
- **A program's environment is a parameter of its start**: nothing here sets a variable for itself.
- **Tests** are mcpplibs.mtest programs (`tests/unit`), every case covering a requirement of
  `tests/ledgers/` with `clause{"ID"}`; they use `luban.testkit`'s isolated homes and never a
  person's. A package that ok images use has its own (`services/xbus/tests`), without the test kit:
  CI also builds them as images (`tools/ci/images.sh`) and runs the same bytes on every system.
- **Privacy**: nothing identifies a person (`tools/lint.sh`).
- Commits: `<type>(<scope>): <description>`; CI passes on Linux (x86_64, aarch64), macOS and Windows.
