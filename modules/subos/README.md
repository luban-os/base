# luban.subos

The subsystem of environments xlings and Luban share, after [opensubos](https://github.com/openlifa/opensubos): where the
things of an instance lie, what it declares, the policy it is entered under, and the start of a program into it.

| In `src/` | What it holds |
|---|---|
| `*.cppm` | the model: an instance, its declaration, its owner, its policy; `confine`, the one start into a sandbox |
| `backend/` | the environment openkal holds, through `luban.subos-core` (luban-os/subos): the one place here that imports openkal |
| `kit/` | a policy and what the host can do, made a sandbox: held by openkal, bubblewrap, Landlock, proot, or a home of its own; `boundary` says how it is held, in one of three words |
| `sandbox/` | what a sandbox is as data, what this host can do, its network, the tools it runs, the confined worker |
| `root/` | a system's root: its format, its generations, `/etc`, the library cache, how it is seen |
| `session/` | one running sandbox for an instance: its supervisor, its first program, the broker |
| `service/` | the verbs of a root, with one writer at a time |
| `image/`, `carrier/` | disk images written here, and what runs a root where the host has no Linux kernel |
| `host/` | the worker's side of a system |

- It imports neither xlings nor Luban: what it needs of them is handed in, as `Ports` and as the program of the host door.
- It is not [luban-os/subos](https://github.com/luban-os/subos), which describes and holds one environment over openkal, for a run.
- A boundary that is missing is refused, not left out.
- A session says what runs in it and how it was started. One that is ended asks each command to end, waits as long as it was told, and then ends.
- Presenting a root starts no program: its links, its `/etc` and its library cache are written from the content table, on a host that could not enter it too.

`tests/unit/test_subos_*.cpp`, `test_root_*.cpp`, `test_service.cpp`, `test_persona.cpp` and `test_std_loader.cpp` test it.
