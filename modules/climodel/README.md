# luban.climodel

A command line as one declared tree, and what is derived from it: parsing, help, a reference as JSON, completion.

```cpp
import luban.climodel;

using namespace luban::climodel;
const spec::CommandSpec root{.name = "tool", .children = {{.name = "list", .description = "what there is", .effect = "read"}}};
auto help = spec::render_help(root, root, "tool", spec::Level::Common);
```

| Module | What it holds |
|---|---|
| `luban.climodel` | `CommandSpec` with its arguments, options, level, category and examples; validation, help, suggestions, completion |
| `luban.climodel.cmdline` | the same tree as an `App` of mcpplibs.cmdline, which parses |

- A category (`GroupSpec`), an example and the heading of an option are data: `help_json` has them, and a program
  that draws pages of its own reads them. `render_help` lists by level.
- It knows no command by name: xlings and Luban each declare their own tree.

`tests/unit/test_cli_model.cpp` tests it.
