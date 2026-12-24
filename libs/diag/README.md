# luban.diag

One problem told to a person or a program, as one object: a level, a stable code, a line that says what happened, where the
constraint came from, the facts, and ways out, each with a command that runs as written.

```cpp
import luban.diag;

luban::diag::Diagnostic d{.code = "tool.missing", .summary = "`cmake` is not installed",
                          .actions = {{.label = "install it", .command = "xlings install cmake"}}};
std::print(std::cerr, "{}", luban::diag::render(d));    // to_json(d): the same as a record
```

| Function | What it holds |
|---|---|
| `render`, `to_json` | the text and the record |
| `validate` | what breaks the shape: a warning or an error with no way out, say |
| `check` | a diagnostic held against the table of codes a program declares |

- It writes nowhere: what becomes of the text is the program's.

xlings and Luban, whose tables are checked with it, test it.
