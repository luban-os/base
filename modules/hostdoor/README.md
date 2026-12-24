# luban.hostdoor

The host door: what a program asks of the system it runs on that openkal does not define, such as who it runs as, who owns
a file, or a right that a person has to give. This package is the protocol, its client and the frame of a provider.

```cpp
import luban.hostdoor;

luban::hostdoor::Client door{luban::hostdoor::in_process(provider)};    // or `start`: a provider that is a program
if (auto why = door.unavailable("elevate")) return refuse(*why);
auto who = door.call("identity");
```

| Type | What it holds |
|---|---|
| `Provider` | verbs, each offered with what does it or declined with the reason |
| `Client` | a verb called; an answer is a value, `Unavailable` or `Failed`, the last two with why |
| `Transport` | the way between: in this process, over a channel, a program that is started, or none |

- What a system answers is [hostdoor-host](../hostdoor-host)'s; this package makes no call on a system.

`tests/unit/test_hostdoor.cpp` tests it.
