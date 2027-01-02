# Architecture

`base` holds what two or more of xlings, Luban, xdesk and ohal use: the SubOS subsystem, the door to the host, the
layer over the system, the bus and libraries. It is built on one direction: it imports the standard library,
mcpp-index's libraries and itself, never a user's module, and what it needs from a user is passed in.

## The problem

One set of sources is built for Linux, macOS and Windows, and part of it as an ok image, one file that runs on all
three. Headers and calls differ per system, and an image's C library answers some POSIX calls differently.

## The model

- **ok image**: a program built for `<processor>-openkal`; the system it runs on is known when it is loaded.
- **binding unit**: a source file that may read a system's headers; `tools/lint.sh` says which files those are.
- **host door**: verbs for what openkal does not define of a system; a provider offers each, or says why not.

## Parts

```text
 subos ---------------+                      xbus (the library and the program)
   |                  |                                 |
 okelf                |                                 |
   |                  |                                 |
 platform ----+     hostdoor-host                       |
   |          |       |                                 |
 runtime      hostdoor                        openbus, telemetry
```

| Part | What it answers | Uses |
|---|---|---|
| `specs/` | [openbus](../specs/openbus/SPEC.md), a bus; [opensal](../specs/opensal/SPEC.md), a surface | `std` |
| `sha`, `archive`, `okelf`, `http`, `git`, `autostart`, `climodel`, `diag`, `guard`, `journal`, `testkit` and others | one thing each | `platform`, in part |
| `hostdoor`, `hostdoor-host` | the door's protocol; what a host system answers | `mcpplibs.os` |
| `platform` | what a program asks of a system beyond `mcpplibs.os`, a unit each | `runtime`, `hostdoor` |
| `subos` | instances, policy, roots, sandboxes, sessions, images | `platform`, `hostdoor`, `okelf`, `journal`, `sha` |
| `xbus` | openbus's router, node library and program | `openbus`, `telemetry` |

## How it goes

A confined start, for a session (`modules/subos/src/session/supervisor.cpp`) or a worker (`modules/subos/src/sandbox/worker.cpp`):

1. `confine::start` (`modules/subos/src/confine.cpp`) starts a backend's command, or the program itself, as one unit.
2. The program inside calls `confine::arrive`: over the channel at its input it says it is there, and waits.
3. `start` then runs pasta into the new namespace if asked, and lets it go on. One that is late is ended.

Where the system gives no name space, okrun runs the client's own image in the place of a backend's command, and that image
starts the program (`modules/subos/src/backend/held.cpp`): only a loader at an address of its own can give a program its names.

A host question (`modules/subos/src/sandbox/door.cpp`) is answered in process natively; an image asks a program it names.

## Decisions

| Decision | Because | Instead of |
|---|---|---|
| `subos` is handed `Ports` and the door program | base imports none of its users | importing `xlings.*` |
| What a connection may do is a list written by whoever makes it (openbus §7.6) | it can be read, compared and told; one that is forgotten permits nothing | a function each router brings |
| A program saves content and another goes on from it (openbus §13) | it crosses versions, systems and processors, and holds no secret | a copy of its memory |
| An environment with no kernel boundary is refused | a view or a redirect is not a boundary | starting with less |

## What holds it

| Guarantee | Fails when it no longer holds |
|---|---|
| imports go one way; headers and preprocessor branches stay in binding units | `tools/lint.sh` |
| copies and mode changes go through primitives that hold in an image | `tools/check_host_calls.sh` |
| each requirement of `tests/ledgers/` is met by a passing case | `mtest gate` |
| the test images of `xbus`, built once, pass on four hosts | CI jobs `images`, `run` |

## Limits

- Nothing checks that two repositories use a package, or which of base's packages may use which.
- The rule is about imports only: `subos` knows an xlings home's layout and names `xlings` commands in messages.
- A start is held by the kernel on Linux, by name spaces or, without them, by Landlock from 6.2 on. On macOS and Windows a
  session is told what is its own, and says that nothing holds it. A network of a start's own needs a name space.
- Ledgers are judged on Linux and Windows, not macOS; of the images, only `xbus`'s are built here.
