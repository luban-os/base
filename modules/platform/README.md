# luban.platform

What a program asks of the system it runs on beyond `mcpplibs.os`: the only place where the headers of Linux, macOS and
Windows are read for it. The interface is the same everywhere, and `mcpp.toml` chooses the units that answer.

```cpp
import luban.platform;

namespace platform = luban::platform;
if (auto same = platform::file_identity(path)) remember(*same);    // nothing where the file is not there
platform::write_file_atomic(path.string(), text);                 // whole or not at all, on every system
```

| In `src/` | What it holds |
|---|---|
| `os/` | this program and its image, files and links, writes that are whole or not at all, the terminal, the language |
| `process/` | programs started, ended and spoken with; their output as it comes |
| `fs/` | what a file system can do, measured where it is; files placed beneath a directory without following links |
| `net/` | a local socket, TCP on the loopback, the sockets of a session |
| `isolation/` | what Linux holds a program with: namespaces, mounts, seccomp, Landlock |
| `triple/` | which system and processor this is |

- What a system does not have is answered as absent; no caller asks which system it is on to find out.
- It holds no policy: what may be done is decided above, in [subos](../subos).

`tests/unit/test_platform_*.cpp` and `test_process_terminal.cpp` test it.
