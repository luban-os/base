# luban.xbus

The implementation of [openbus](../../specs/openbus): the router, the library a program is on the bus with, and the program
`xbus`, which is a router and shows what is on the bus.

```cpp
import luban.xbus.node;

auto node = luban::xbus::Node::connect({.name = "clock"});
if (!node) return refuse(node.error());
(void)(*node)->offer("service/clock/now", {}, [](luban::xbus::Call call) { call.reply(now()); });
```

| In `src/` | What it holds |
|---|---|
| `node.cppm` | `Node`: offer, call, subscribe, publish, streams, regions; it finds the router again after a loss |
| `router.cppm` | `Router`: names, channels, links to other routers; it reads envelopes and no body |
| `address.cppm` | where a router is, said the same on every system |
| `raw.cppm`, `conn.cppm` | bytes to a router uninterpreted, and one connection's bytes |
| `backend/` | what it asks of a system: POSIX, Windows, or openkal in an image |
| `main.cpp` | `xbus router`, `ls`, `call`, `pub`, `sub`, `monitor`, `top`, `stats`, `topology`, `bench`, `dump`, `profile` |

- One thread carries a node or a router: a handler that takes long answers from a thread of its own.
- Who may call what is not judged here: the owner of an endpoint is told who asks.

`mcpp test -p xbus` runs its cases; CI builds them as images too, and runs the same bytes on every system.
