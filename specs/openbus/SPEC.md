# openbus Specification, version 0.3

## 1. Scope

openbus is a message bus for everything a system talks to: devices, applications,
services, virtual devices, other systems on the same machine, other machines. It
defines one model -- nodes offer endpoints at paths -- six ways of interacting,
one frame format, discovery, routing between routers, identity and
permissions, quality of service, and what every router must tell about
itself. It says nothing about how an implementation is built.

openbus does not define a transport. Any ordered, reliable byte stream carries it
(a local socket, a virtual machine's serial port, vsock, hvsocket, a network
connection); a transport says what more it can do (pass descriptors, share
memory).

## 2. Nodes, endpoints, paths

2.1 A **node** is a participant: a process, a component of one, a device's agent.
It has a 128-bit identifier, chosen at random when it connects, a name, and an
actor (openas text form).

2.2 An **endpoint** is what a node offers at a path. Its kind is one of
`service` (called), `topic` (subscribed to), `device` (called and subscribed to),
`stream` (opened) or `region` (mapped).

2.3 A **path** is segments separated by `/`. A segment is 1 to 64 characters of
`a-z`, `0-9`, `.`, `_`, `-`. A path has 1 to 32 segments and at most 512
characters.

2.4 The conventional roots: `host/<host-id>/...` for a machine;
`host/<host-id>/system/<name>/...` for a system on it; under either,
`service/...`, `topic/...`, `device/<class>/<n>`, `app/<app-id>/...` and `bus/...`
(the router's own).

2.5 A **pattern** is a path whose segments may be `*` (exactly one segment) or
`**` (any number of segments, zero included). Patterns are used to subscribe
and to discover; of them a tree alone is offered (§5.6).

2.6 **One way in.** There are no clients and servers on the bus, no upper or
lower side: every node exposes objects (offers endpoints), discovers objects
and uses them (calls, subscribes, opens, maps) the same way, as far as it is
allowed. A device's driver, a service, an application, a window, a virtual
device are all nodes.

2.7 **Objects and interfaces.** An endpoint is an object: its path, the
interfaces it implements (field `interface`, repeated:
`<specification>.<name>@<version>`, as `openhal.display@0.3`), its properties
(fields of the offer: what a resource is -- capacity, bandwidth, where it is)
and its state (a topic under it). `resolve` takes field `interface` and answers
the endpoints implementing it, whoever offers them: what a consumer needs is
an interface, not a node. A specification that defines an interface (openhal
for devices, opensal for surfaces) says what calling it, its topics and its
streams carry.

2.8 **Composite objects.** A node may offer an object made of others -- a
virtual device whose members are devices on other nodes -- implementing the
same interface as its members. Its offer names its members (field `member`,
repeated: their paths) and how it combines them (field `policy`). The bus
neither knows nor cares that it is composite.

2.9 Scopes, narrowest first: `node`, `host`, `system`, `link`, `network`. A
broadcast and a discovery reach as far as their scope says; a broadcast of a
node that is placed (§7.5) reaches the nodes of its place.

## 3. Interactions

| Interaction | Frames | Meaning |
|---|---|---|
| call | `call` → `reply`... `reply-end`; `cancel` | A request and one or more replies. A call may carry a deadline; past it the router answers `error(deadline)`. |
| publish/subscribe | `subscribe`, `unsubscribe`, `publish` | A topic's messages to every subscriber whose pattern matches. A topic offered `retained` keeps its last message for a new subscriber. |
| broadcast | `broadcast` | To every node in the scope; delivery is not promised. |
| stream | `stream-open`, `stream-data`, `credit`, `stream-close` | An ordered flow between two endpoints, both ways, with credit: a sender sends no more than it was granted (payload bytes). The opener names its window in the envelope (field `credit`); the other side grants its own with a first `credit` frame (field `bytes`), which is the stream's acceptance, and each grants again what it has read. Its data and its end are frames of one priority: the end arrives after all that was written. |
| event | `event` | A 64-bit value; events not yet read may be merged into one (the last value, a count). |
| region | `region-announce`, `region-attach`, `region-release` | Memory both sides map (§6). Messages refer into it by offset; nothing is copied. |

A call that is long-running work is a **task** (§9): its replies carry the
task's state.

## 4. Frames

4.1 Every frame is a 24-byte header, little-endian, then `length` bytes of
payload:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | magic `O` `B` |
| 2 | 1 | version (1) |
| 3 | 1 | kind (§4.2) |
| 4 | 2 | flags (§4.3) |
| 6 | 2 | codec (§4.4) |
| 8 | 4 | channel: the call, subscription, stream or region it belongs to |
| 12 | 4 | sequence |
| 16 | 4 | length of the payload |
| 20 | 4 | trace: the low 32 bits of the trace identifier |

4.2 Kinds: 1 hello, 2 welcome, 3 offer, 4 withdraw, 5 resolve, 6 resolved,
7 call, 8 reply, 9 reply-end, 10 cancel, 11 subscribe, 12 unsubscribe,
13 publish, 14 broadcast, 15 stream-open, 16 stream-data, 17 stream-close,
18 credit, 19 event, 20 region-announce, 21 region-attach, 22 region-release,
23 error, 24 ping, 25 pong. A receiver skips a kind it does not know and
answers `error(unknown-kind)` when the frame expected an answer.

4.3 Flags: bit 0 `trace-full` (the payload starts with a 16-byte trace context:
the 64-bit trace identifier, the 64-bit span); bit 1 `descriptors` (the
transport carried descriptors with this frame); bit 2 `region-ref` (the payload
is a region reference, §6.4); bits 3-4 priority (0 control, 1 interactive,
2 bulk); bits 5-6 reliability (0 reliable, 1 latest, 2 best-effort); bit 7
`more` (a fragment; the next frame of the channel continues it); bits 8-11, with
`descriptors`, how many descriptors travel beside the first, so at most 16. A
frame's descriptors travel whole or not at all: where the way to the receiver
does not carry one of them, the frame arrives with none and without the flag.

4.4 Codecs: 0 raw bytes, 1 JSON (UTF-8), 2 fields (§4.5); 0x100 and above are an
endpoint's own, named in its offer. A router never decodes a payload it only
forwards.

4.5 **Fields** is the codec of every control frame: a sequence of
`(key length: u16, key, value length: u32, value)`, keys UTF-8, values bytes;
a key may repeat (a list). Unknown keys are ignored.

4.6 A payload is at most 1 MiB. Larger data is a stream (fragments, flag
`more`) or a region.

4.7 **Addressed frames** -- `call`, `subscribe`, `publish`, `broadcast`, `event`,
`stream-open` -- start their payload with an envelope: a 32-bit length, then
fields (§4.5); the rest is the body, in the frame's codec. The envelope names
the target (`path`, or `pattern` for a subscription, `scope` for a broadcast);
a router reads and rewrites only the envelope -- adding `from` (the sending
node), `actor` (§9.3) and `via` (the links crossed) as it forwards -- and never
the body. Every other frame's payload is fields (control) or a body, by kind.

4.8 Channels are chosen by the side that opens them -- a call, a subscription,
a stream, a request to the router -- and are unique on that connection while
open. A router's channels have the high bit set, a node's do not, so the two
never meet on one connection. A router maps a channel on one connection to a channel of its own on the
other; replies, stream data, credit, cancels and region frames follow the
mapping back. A channel ends with its connection: what was asked on it is
answered `gone` on the asking side, and the answering side sends nothing for it
on the next connection, where the same number is another's.

## 5. Connecting, discovery, liveness

5.1 A node's first frame is `hello`: fields `openbus` (`0.3`), `node`, `name`,
`actor`, `feature` (repeated), `transport` (what the connection can do:
`descriptors`, `regions`). The router answers `welcome`: `router`, `host`,
`scope`, `feature` (the intersection), `limit-payload`, `limit-queue`. Either side
uses only features both named.

5.2 `offer` (fields `path`, `kind`, `codec`, `retained`, `verb`... §9) registers
an endpoint; the router answers `resolved` or `error(taken)`: a path has one
offering node. `withdraw` removes it. A path not starting with `host/` is
relative to the router's root (the `root` field of `welcome`); a router stores
and reports absolute paths. A pattern starting with `*` or `**` asks everywhere
the router knows of; any other is placed like a path.

5.3 `resolve` (field `pattern`, and optionally `interface`) answers the endpoints
matching it, in `resolved` frames (fields `path`, `kind`, `node`, `via`: the
links on the way; `interface`, repeated), then `reply-end`.

5.4 A connection is the lease. When it ends, every endpoint of the node is
withdrawn, its subscriptions dropped, its calls answered `error(gone)`; when a
link ends, every endpoint learnt through it is withdrawn.

5.5 Devices are discovered by their hardware layer (openhal) and offered by the
node that owns them, at `device/<class>/<n>`, with fields describing the
resource: `capacity`, `free`, `bandwidth`, `latency` (§7.3).

5.6 **A tree.** A node that answers for whatever is beneath a path offers all of
it at once, as `<path>/**`, of kind `service`, `device` or `stream`: the names in
it are its own to know, and cost the router nothing. A call or a stream goes to
the endpoint offered at its path; where there is none, to the nearest tree above
it (`a/b/**` has `a/b` and all beneath). What is in a tree is its node's alone:
an offer of another's there is `error(taken)`; one that was there before the tree
stays. `resolve` answers a tree at the path it
was offered at: for a pattern that names that path, and for a path that has no
endpoint of its own and is in it. Offering one takes permission for all of it: a
pattern of `offer` that ends in `**` and names its path. A connection is told of
a tree where it may use something in it.

## 6. Regions

6.1 A region is memory both sides map. `region-announce` (fields `id`, `size`,
`kind`, `placement`, `coherence`, `tier`, `format`) offers it; its handle travels
with the frame (descriptors) where the transport carries them.

6.2 Kinds: `memfd`, `shm` (a named shared-memory object), `dmabuf`, `cuda-ipc`,
`metal-shared`, `rdma`, `ivshmem` (memory a virtual machine and its host share
through an inter-VM shared-memory device: the host maps a file, the guest the
device's memory BAR; no handle travels -- both sides find it by `placement`,
the device's path, and the region starts at offset 0 of it), `inline` (no
shared memory: the data is copied in the reference frames, after the 24-byte
reference, in pieces). A side that maps a
region answers `region-attach` (field `id`); one that cannot (the kind is not
its, or the handle did not travel: a link, a platform without descriptors)
answers `region-release` with fields `id` and `error` = `region-kind` -- not an
`error` frame, which would end the stream -- and the sender announces it again
as `inline`; every fallback is counted (§8).

6.3 `placement` is the path of the node or device whose memory it is;
`coherence` is `owned` (one writer at a time; ownership moves with a
`region-attach` carrying field `own`, and the former owner may no longer
write), `snapshot` (read-only once announced) or `shared` (several writers,
allowed only over a link that declares itself `coherent`); `tier` is `hot`
(local), `far` (another node's, fetched on access) or `cold` (another node's,
paged out).

6.4 A region reference is `(region id: u32, offset: u64, length: u64,
version: u32)`; the receiver reads the bytes in place.

## 7. Routing, links, quality

7.1 Every host and every system runs one router. Nodes connect to it; routers
connect to each other by **links**. A link is a connection between routers
over any transport: its `hello` names feature `link` and its root. On a link
each side offers the other every endpoint it knows (absolute paths, field
`via`: the routers it came through; fields `node` and `name`: the node that
offers it, which a resolve on the far side reports), and keeps offering and withdrawing as
they change; an endpoint is never offered back to a router in its `via`.
Frames for a path learnt over a link are forwarded over it, subscriptions too.

7.2 Two nodes of one router may ask for `direct`: when the router allows it, it
hands each a connected channel (by descriptor) and their frames no longer pass
through it.

7.3 A link declares what it is: `latency` (microseconds), `bandwidth` (bytes a
second), `coherent` (memory shared over it is coherent in hardware),
`descriptors`, `regions`.

7.4 A router sends control frames before interactive ones before bulk ones. A
subscriber that does not keep up loses `latest` and `best-effort` messages
(counted) and is disconnected for `reliable` ones after `limit-queue`. What one
node may hold at once -- endpoints, subscriptions, calls and streams it opened --
is bounded: what goes beyond is `error(queue-full)`. What a node says of itself
(`name`, `actor`, properties) need not be text, and a router tells of it all the same.

7.5 **A system's socket.** A host's router may open a socket for one system
on it -- a sandbox that shares the host's kernel and has no router of its
own: `bus/system` (its body the system's name) answers `socket` (where it
listens) and `root` (`host/<host-id>/system/<name>`). A node that connects
there is placed under that root whatever its `hello` says: its relative paths
are taken from it, it offers and publishes only under it (`error(denied)`
otherwise), and it is never a link (a router there could offer paths outside
it). It calls, subscribes to and opens whatever the host's router offers, as
far as it is permitted (§7.6). Region handles cross the socket as on any other. A router
bounds how many connections come through one such socket.

7.6 **Permissions.** A router holds for each connection what whoever is at its
other end may do: for each of `offer`, `call`, `open`, `subscribe` and
`publish`, the patterns of the paths it may name. Whoever made the connection,
or the name it came through, wrote them; nothing a node says of itself changes
them. **Where nothing is written, nothing is permitted**: the connection is
answered its `hello` and `ping`, and `error(denied)` for everything else.

- What a connection may do nothing with, it is not told of: not by `resolve`,
  and over a link not by `offer`.
- A subscription carries what both its pattern and the permissions name;
  `denied` where the two have no path in common.
- A `broadcast` is as a publication at `bus/broadcast` where its sender is
  placed, and is heard by whoever may subscribe to that where they are.
- Over a link each router writes its own for the other: what the other side's
  nodes may use here, and which paths it may offer and publish here. A call
  through several routers needs the permission at each.
- An endpoint may refuse more, by actor (§9.3) or by what is asked.

## 8. What a router tells

Every router offers, at `bus/` under its root:

- `bus/stats` (service): per endpoint and per node, messages, bytes, errors,
  drops and region fallbacks in each direction, queue depths, and a latency
  histogram (§8.1) for calls and publishes.
- `bus/trace` (topic): a frame's header, direction, endpoint path, size and
  time, for every frame routed while anybody subscribes; payloads only when
  asked (field `payload`).
- `bus/topology` (service and topic): nodes, endpoints, links and the
  transport each actually uses.
- `bus/verbs` (service): every endpoint's verb description (§9).

8.1 A latency histogram has 64 buckets; bucket `i` counts values in
`[2^i, 2^(i+1))` nanoseconds (bucket 0 also counts 0). Its percentiles are
reported as a bucket's upper bound.

8.2 **The router is an object of its own bus**: its endpoints implement
`openbus.router@0.3` -- `bus/stats`, `bus/topology`, `bus/verbs` and `bus/links`
(read), `bus/telemetry` (§8.3), `bus/link` (link this router to the router
there; effect `external`: its body an address, or a JSON object with `to`, the
address, and `permissions`, an object with the lists of §7.6, which are what the
other side may do here), `bus/unlink` (its body a router or a root),
`bus/system` (§7.5, where the router opens systems' sockets), and the topic
`bus/trace`. Every one of them is called, and told of by `resolve`, as far as
it is permitted, like any other endpoint: a node that is kept to its own place
sees neither the bus nor who else is on it. Joining two machines'
buses is a call, and who may make it is decided the same way.

8.3 **Everything on the bus is observable the same way**: an endpoint that
implements `openbus.telemetry@0.1` answers its process's telemetry. A router
offers it at `bus/telemetry`; a node offers it at `node/<its id>/telemetry`
(property `name`) unless it says otherwise. The call's body is one request:

| Request | Answer (JSON) |
|---|---|
| `dump` (or empty) | `telemetry`, `program`, `started`, `uptime_ns`, `profiling`, `metrics`, `state` (what each part provides; a part that failed is named with why), `recent` (the flight recorder's last records), `recorded` |
| `metrics` | `metrics`: `counters`, `gauges` (`value`, `high`), `histograms` (`unit`, `count`, `sum`, `p50`, `p90`, `p99`, `max`, `buckets` as `[i, n]` pairs in §8.1's layout) |
| `recent [n]` | `recent`: the last `n` records (`t_ns`, `kind` log/span/mark, `level`, `thread`, `category`, `name`, `dur_ns`, `fields`) |
| `trace` | the recorded spans and marks as Chrome trace events (`traceEvents`) |
| `profile on`, `profile off` | `profiling`: while on, every span is recorded (effect `reversible`) |
| `level <trace\|debug\|info\|warn\|error>` | `level`: the log file's level |
| `reset` | `reset`: the metrics zeroed |
| anything else | `error` and `requests` (the ones it knows) |

An answer larger than a frame comes as several replies; the JSON is their
concatenation. A router's `dump` also carries, under `state`, its topology and
statistics (`xbus.router.<id>` in XBus).

8.4 **Logs are streams.** A program's log is offered as a stream at `.../log`
under the object whose log it is (an application a desktop started:
`service/xdesk/apps/<pid>/log`). Opening it sends the last lines kept (at most
a mebibyte), then each new line as it is written, until the program ends (then
the stream ends) or the opener closes it. Its offer's properties say `bytes`
(how much is kept) and `file` (where it is written, when it is a file).

## 9. Verbs, tasks, actors

9.1 An endpoint may describe what calling it does: fields `verb` (a name),
`effect` (`read`, `reversible`, `irreversible`, `external`: the openas effect
classes), `input` and `output` (JSON Schema), `approval` (`never`, `ask`).

9.2 A task's replies carry field `state`: `submitted`, `working`,
`input-required`, `completed`, `canceled`, `failed`. `input-required` names what
is asked; the answer is a `call` on the same channel.

9.3 Every call carries field `actor`: the actor on whose behalf it is made,
with its delegation chain (openas). A router decides by the connection (§7.6)
and records what it refused; what an actor may, the endpoint decides that knows
what is asked, or whoever writes the permissions.

9.4 **Control.** What drives a system as its user would -- a desktop's input,
its displays (capture, record, attach), its compositor's control -- is
allowed to an `agent` actor only with the system's grant for it (opencaps
`desktop-control`), and each decision on an agent is recorded with the actor,
the path and the operation. A host's display that a person sits at (a window)
is never an agent's. An endpoint whose operations differ (a desktop's
`status` reads, its `end` drives) decides per operation itself.

## 10. Errors

`error` frames carry fields `code` and `message`. Codes: `unknown-kind`,
`malformed`, `not-found`, `taken`, `denied`, `deadline`, `canceled`, `gone`,
`too-large`, `queue-full`, `region-kind`, `version`.

## 11. Versions

0.x versions only add to what travels: kinds, flags, codecs, fields, features. A
field a reader does not know is ignored; a kind it does not know is skipped
(§4.2).

0.2 adds the `ivshmem` region kind (§6.2), a system's socket and `bus/system`
(§7.5), logs as streams (§8.4) and control (§9.4).

0.3 adds permissions (§7.6) and handover (§13). Frames are as they were; a router
of 0.3 permits nothing where nothing is written, and one of 0.2 permitted all.

## 12. Conformance

`openbus.conformance` checks a router through two connections it opens, to which
everything is permitted: the
handshake, offer and resolve, a call and its replies and a cancel, a
subscription with a pattern and a retained topic, a broadcast, an event, a
stream's credit, a frame of an unknown kind, an oversized payload, a withdrawal
when a node leaves, and `bus/stats`, `bus/topology` and `bus/verbs`.

## 13. Handover

13.1 A program that can go on as another one of itself -- newer, or in another
place -- offers `openbus.handover@0.1` at `node/<its id>/handover`. What goes from
one to the other is **content in files**, in a format the program names. Never its
memory, and never handles, permissions or keys: the next one gets those anew from
whoever starts it, as they are then.

13.2 The body of a call is a JSON object; `do` says what is asked. Moments are
milliseconds since 1970.

| `do` | With | Answer |
|---|---|---|
| `about` | | `writes`, the format it saves in; `reads`, those it goes on from; `state`: `acts`, `rests`, `waits` |
| `save` | `into`, an empty directory; `by` and `until`, two moments | `saved`, the format: everything it holds is there and it **rests**, doing nothing but answer here; or `later`, why not now, and it goes on as it was |
| `resume` | | it goes on from where it rested: nobody came after it |
| `begin` | `term`, the count of those that acted, this one with them | the one before it has ended: it **acts** from here on. `no` where it has begun already |

13.3 One that is started to go on finds the directory in the environment variable
`OPENBUS_HANDOVER`. It reads, does nothing, and offers this interface when it is
ready: it **waits** then for `begin`. One that cannot go on from what is there ends.
It does not pass the variable on.

13.4 Whoever moves it goes in this order: `save`; give a copy of what was saved to
the next one and start it; wait until it offers the interface; end the first and
see that it has ended; `begin`. Where any step before that end fails, the next one is
ended, its copy dropped, and the first is told to `resume`: nothing has happened.
So never do two act: the first rests from `saved` on, the next waits for `begin`.

13.5 A program that rests goes on by itself at `until`, since whoever moved it may be
gone. Who ends it does so before that moment, or calls it off and begins again. One
that has not saved everything by `by` goes on, answers `later`, and what it wrote
counts for nothing.

13.6 What a program does to the world outside is not in its files. It notes that it
is about to do something before it does it, and that it did it after; of a thing of
which only the first is noted, the next one does not know whether it was done. It asks,
and does not do it again.
