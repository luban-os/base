# luban.archive

A directory, or a list of entries, written as an archive in this process: a tarball of a root, an initramfs for Linux, a CD
image that boots.

```cpp
import luban.archive;

namespace archive = luban::archive;
auto written = archive::write_archive(root, output, archive::ArchiveFormat::CpioNewcGz);    // or why it was not
```

| Function | What it holds |
|---|---|
| `write_archive` | a directory as `TarGz`, `CpioNewcGz` or `Iso9660` |
| `write_tar_gz` | a directory as a tarball, with the owners it has or all of them root |
| `write_tar_gz_entries` | entries said one by one, for a host that cannot make the links they hold |

- Links are stored as links and never followed.
- It reads no archive. libarchive (mcpp-index) does the formats.

`tests/unit/test_archive_write.cpp` tests it.
