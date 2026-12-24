# luban.http

Files fetched over HTTPS from the first of several sources that gives them, and hosts asked whether they answer. The client
is mcpplibs.tinyhttps.

```cpp
import luban.http;

auto got = luban::http::download_file({.destFile = file, .urls = {first, second}});
if (!got.success) return refuse(got.error);    // got.failure: the source, the transfer, this machine, or cancelled
```

| Function | What it holds |
|---|---|
| `download_file` | one file: sources in order, retries, a watch on the speed, a check of what arrived |
| `query_remote_meta`, `query_content_length` | what a source says of a file |
| `probe_url` | whether a host answers, and how fast |
| `resolve_proxy` | the proxy a URL is reached by |

- It logs nothing: the proxy used and the reason of a failure are in the answer.

`tests/unit/test_freshness_get.cpp` tests it, and xlings' cases of downloads.
