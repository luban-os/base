# luban.okelf

An ELF file read and written in this process: its interpreter, search path, soname and needed libraries, and the notes of an
ok image. It does what patchelf did for xlings and libxpkg.

```cpp
import luban.okelf;

auto facts = luban::okelf::inspect(file);                                          // a few kilobytes, whatever its size
auto done  = luban::okelf::edit(file, {.interpreter = loader, .soname = "libx.so.1"});
```

| Partition | What it holds |
|---|---|
| `read` | the headers and the dynamic section |
| `edit`, `layout` | what is asked, and where the new bytes go: in place, or in a segment after the last |
| `verify` | the written file read again and checked before it takes the name |
| `ok` | what an ok image requires |
| `file` | ranged reads, in the byte order of the file |

- An ok image is never written: its signature covers its bytes.
- A file that fails its check leaves the original as it was.

`tests/unit/test_okelf.cpp` tests it.
