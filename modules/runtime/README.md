# luban.runtime

What every program needs and none may own: a token by which work is paused or cancelled.

```cpp
import luban.runtime.cancellation;

luban::runtime::CancellationToken token;
token.cancel();                 // from any thread
token.throw_if_cancelled();     // in the work
```

- It is the standard library alone, because `platform` stands on it.
- What a pause or an end means is the work's: nothing is stopped by force.

The cases of `platform` and xlings, which wait on it, test it.
