# luban.sha

SHA-256 and SHA-512 in this process, so that a check of a download depends on no tool of the machine.

```cpp
import luban.sha.sha256;

auto digest = luban::sha256::hex("text");
auto of_file = luban::sha256::hex_file(file);    // nothing when it cannot be read
```

| Module | What it holds |
|---|---|
| `luban.sha.sha256` | `Hasher`, `hex`, `hex_file` |
| `luban.sha.sha512` | `Hasher`, `hex`, and `crypt`: the hash of a password as `/etc/shadow` has it |

`tests/unit/test_sha256.cpp` and `test_sha512.cpp` test it against the published vectors.
