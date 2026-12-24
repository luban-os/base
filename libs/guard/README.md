# luban.guard

Asking before something that cannot be undone, and the yes as a value: a function that takes a `UserConfirmed` cannot be
called without one, and only `ask` makes it.

```cpp
import luban.guard;

auto asked = luban::guard::ask(asker, {.id = "remove", .question = "remove it?"}, yes_was_given, "-y");
if (asked.token) remove_it(*asked.token);
```

| Type | What it holds |
|---|---|
| `Asker` | who is asked: a terminal, the answers an agent declared, a program that shows a question |
| `Asked` | how it went: confirmed, declined, or nobody to ask |
| `UserConfirmed` | that a person said yes, and how |

- It has no terminal of its own: the program brings the `Asker`.

`tests/unit/test_guard_observe.cpp` tests it.
