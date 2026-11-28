# webc — the client side of a native app talking to web servers

webc is for native desktop and mobile apps that replace a JavaScript client:
the UI is drawn natively (Raven, CUI, ImGui, sokol, ...) and talks to remote
web servers over HTTP, WebSocket and Server-Sent Events, the way a browser app
uses `fetch`, `WebSocket` and `EventSource`. Client only — it makes requests,
it never listens. See [ROADMAP.md](ROADMAP.md) for the scope in detail and
what's planned.

Every piece is a single stb-style header. Copy the ones you need:

| Header         | What                                                     | Maintained as |
| -------------- | -------------------------------------------------------- | ------------- |
| `webc.h`       | HTTP/1.1, WebSocket (RFC 6455) and SSE client             | generated from `net/` |
| `webc_mailbox.h` | mailbox: network/worker threads push, the UI thread pops | one file |
| `webc_json.h`  | JSON parser and writer                                   | one file |
| `webc_phx.h`   | Phoenix Channels V2 framing (needs `webc_json.h`)        | one file |

The rule: a package that needs many files (platform backends, protocol code
kept separate from I/O) lives in a directory and is amalgamated with
`tool/singleh`; a small one is maintained directly as one file here.

Each header is used the same way — declarations everywhere, and in exactly
one C file the implementation:

```c
#define WEBC_IMPLEMENTATION        // webc.h
#define WEBC_MAILBOX_IMPLEMENTATION  // webc_mailbox.h
#define WEBC_JSON_IMPLEMENTATION   // webc_json.h (also needed by webc_phx.h)
#define WEBC_PHX_IMPLEMENTATION    // webc_phx.h
#include "webc.h"
#include "webc_mailbox.h"
#include "webc_phx.h"
```

## Goals

- **Minimal dependencies.** A C11 compiler and the system libraries. No
  vendored TLS, no zlib, no GPL, no `base.h`.
- **The OS's network stack and TLS.** Certificates come from the system
  store, so they stay up to date without the library shipping a CA bundle.
- **One protocol implementation.** HTTP/1.1, WebSocket framing and SSE are
  written once in portable C with no I/O; only the byte stream (TCP + TLS)
  differs per platform.
- **Streaming.** HTTP bodies are delivered as they arrive (e.g. LLM tokens
  over SSE).
- **Fits any render loop by staying out of it.** Callbacks on network
  threads; the library never owns the app's loop.
- **Lightweight.** About 4k lines for the network client.

## Platforms

| Platform        | Transport                    | TLS                                          |
| --------------- | ---------------------------- | -------------------------------------------- |
| macOS / iOS     | Network.framework            | Network.framework (system trust)             |
| Linux, BSDs     | POSIX sockets + `poll`       | system `libssl` loaded at runtime (`dlopen`) |
| Windows 8+      | Winsock + `select`           | SChannel (Windows certificate store)         |
| Browser (Emscripten) | the browser's `WebSocket` and `fetch` | the browser's |

On Unix the build needs no TLS headers or library: OpenSSL 1.1, OpenSSL 3 or
LibreSSL is found at runtime (`libssl.so.3`, `libssl.so.1.1`, ...). Set
`NET_LIBSSL=/path/to/libssl.so` to pick one explicitly. Define
`NET_BACKEND_UNIX` (with `WEBC_IMPLEMENTATION`) to use the POSIX backend on
Apple systems too.

Link `webc.h` with:

- Apple: `-framework Network -framework Security`
- Windows: `ws2_32 secur32 crypt32 bcrypt`
- Elsewhere: `-ldl -lpthread`
- Emscripten: `-lwebsocket.js`

In the browser build `websocket_*` runs on the browser's `WebSocket`
(`net/websocket_emscripten.c`) and `http_*` on `fetch`
(`net/http_emscripten.c`, an `EM_JS` shim; the body streams through a
`ReadableStream` reader, so `on_data` and SSE work as natively). Callbacks
run on the main thread between frames, so hand them off as on native (see
below) and the same code works on both. The browser owns the connection:

- timeouts, `ping_interval_ms`, `max_message_size` and WebSocket `headers`
  are ignored; authenticate with a query parameter or a subprotocol;
- forbidden request headers (`Host`, `Cookie`, `User-Agent`, ...) are
  dropped, and CORS decides what is reachable and which response headers
  are visible;
- redirects are followed by the browser (`max_redirects = -1` gives
  `redirect: "manual"`, an opaque status 0);
- a network failure is `NET_ERR_CONNECT` with no more detail;
- `on_open`'s `res` has no headers, WebSocket close codes other than 1000
  and 3000–4999 are sent as 1000, and text messages stop at an embedded
  NUL.

`webc_mailbox.h` needs `-lpthread` outside Apple and Windows; `webc_json.h`
needs `-lm` where libm is separate.

### libssl on Unix

| System | Ships | File tried |
| ------ | ----- | ---------- |
| Linux (current distros) | OpenSSL 3 | `libssl.so.3` |
| FreeBSD 14 | OpenSSL 3 (base) | `libssl.so.30` |
| Linux (older) | OpenSSL 1.1 | `libssl.so.1.1`, `libssl.so.111` |
| OpenBSD, DragonFly | LibreSSL (base) | `libssl.so` |
| NetBSD, illumos | OpenSSL (base) | `libssl.so` |

The ~30 `SSL_*` / `X509_*` functions used are declared in the core and
resolved with `dlsym`, so no OpenSSL headers are needed: only functions
common to OpenSSL 1.1, 3 and LibreSSL, TLS 1.2 minimum, and libssl is loaded
only for `https://` and `wss://`. Known CA bundle paths are loaded as well,
for systems whose OpenSSL has another default directory.

### Design decisions

| Question | Decision |
| -------- | -------- |
| Native WebSocket APIs (`nw_ws`, `WinHttpWebSocket`) | Not used. One WebSocket implementation over the core behaves the same everywhere (pings, close codes, limits) and is tested once. |
| Windows TLS | SChannel through SSPI: WinHTTP gives HTTP, but no byte stream for WebSocket framing. Windows 8+; protocol versions follow the system's policy. |
| HTTP version | HTTP/1.1 with keep-alive and a per-host limit of 6. No HTTP/2: a UI client's requests don't need multiplexing to be fast. |
| Compression | Not requested (`Accept-Encoding` is never sent), so bodies are identity and no zlib is needed. |
| Proxies | None yet. Network.framework applies the system proxy; elsewhere `CONNECT` would go in the core, if a user needs it. |

### Where it has run

macOS (both backends, against local servers and real ones: `make -C
net/tests check-live` runs HTTPS, a redirect, WSS and the badssl.com hosts,
which must be refused) and the browser build under node. The Linux, BSD and
Windows backends compile (Windows with MinGW-w64) but have not been run
there yet; the libssl file names above are from documentation.

## Conventions

Every object is configured sokol-style: fill a `*_desc` struct with
designated initialisers and pass it to the constructor. Zero fields take
their defaults, and the desc is copied, so a compound literal is fine.

Public names are short and unprefixed (`http_*`, `websocket_*`, `event_source_*`,
`mailbox_*`, `json_*`, `phx_*`): webc is standalone within this ecosystem.

| Kind                                               | Functions            |
| -------------------------------------------------- | -------------------- |
| Background handle (heap, runs on a network thread) | `X_start` / `X_free` |
| Embedded value (no I/O, caller-owned storage)      | `X_init` / `X_free`  |

- Background handles take two structs, `X_start(how, what)`: the `_desc` is
  how to run it (timeouts, callbacks; reusable, NULL for the defaults) and
  the `_request` is the target (`http_request`, `websocket_request`). Responses are
  `_response`; a value's configuration is also a `_desc` (`event_source_desc`).
- Callbacks take the handle first and `user_data` last.
- Protocol actions are separate from lifetime: `websocket_close` sends a close
  frame, `websocket_free` releases the handle.

## Threads and render loops

Callbacks run on a network thread (one per request/connection). `*_free` may
be called from any thread at any time, including from inside a callback; it
never blocks on I/O, and once it returns no callback is running and none will
start.

The UI is updated on its own thread, so each callback copies what it needs
and hands it over:

- **Raven**: `Rtask_post` the copy; Raven queues it and wakes the loop.
- **CUI, ImGui, sokol, GLFW, ...**: push into a `mailbox` (`webc_mailbox.h`)
  and drain it each frame. Its `wake` hook wakes a loop that sleeps
  (`glfwPostEmptyEvent`, ...).

Tag each message with a connection generation and drop stale ones when
popping: freeing a handle stops its callbacks, but what it already queued is
still waiting.

## HTTP

`http_desc` is *how* to send (timeouts, callbacks; reusable, NULL for the
defaults), `http_request` is *what* to send.

Without `on_data` the body is buffered, like `fetch`'s `response.text()`,
and arrives with the status and headers in `on_done`:

```c
static void on_done(http *h, const http_response *res, const net_error *err,
                    void *ud) {
   if (err)
      fprintf(stderr, "error %d: %s\n", err->code, err->message);
   else
      printf("%d %s: %.*s\n", res->status, res->reason,
             (int)res->body_len, res->body); // NUL-terminated too
   // copy what you need and hand it to the UI thread; it calls http_free(h)
}

http *h = http_start(
   &(http_desc){.on_done = on_done},
   &(http_request){
      .url = "https://example.com/data.json",
      .headers = (const char *[]){"Accept: application/json", NULL},
   });
```

With `on_data` the body is streamed instead (SSE, downloads) and
`res->body` stays NULL:

```c
static void on_data(http *h, const char *data, size_t len, void *ud) {
   fwrite(data, 1, len, stdout);
}
```

- `method` defaults to GET, or POST when `body` is set.
- `net_url_encode(s, len, out, cap)` percent-encodes a query value
  (snprintf-style: returns the full length). URLs with `user:pass@` are
  refused; send an `Authorization` header.
- Redirects are followed like `fetch` (up to `max_redirects`, default 5;
  `-1` turns it off): 303, and 301/302 after a POST, become a GET without the
  body; `Authorization` / `Cookie` are not sent to another origin; https to
  http fails. Only the final response reaches the callbacks, and `res->url`
  says where it came from.
- A buffered body over `max_body_size` (default 64 MiB) fails with
  `NET_ERR_TOO_LARGE`; it is never truncated.
- `on_response` runs once the head arrives. `on_done`'s `res` is NULL only
  if no head arrived; its status, reason, `version` and headers
  (`http_header()`) are valid during both callbacks, also after an error.
- A non-2xx status is not an error; `on_done`'s `err` is NULL on success.
- Defaults: 10 s connect timeout, 120 s idle timeout, no total timeout
  (`timeout_ms` bounds the whole request, redirects included, like
  `AbortSignal.timeout`).
- Like a browser, at most 6 requests run at once per host (port and TLS
  included; `#define NET_MAX_PER_HOST` with `WEBC_IMPLEMENTATION` to
  change it), the rest wait their turn, and connections are kept alive and
  reused for 30 s. A kept connection the server has closed is detected
  before reuse; an idempotent request (not POST) that fails on one is sent
  again once on a new connection.
- Your `Host` and `User-Agent` replace the library's; `Content-Length`,
  `Transfer-Encoding` and `Connection` are dropped, since the library frames
  the body itself. In a WebSocket handshake only `Host` can be replaced.

## TLS

`https://` and `wss://` verify the server against the system's trusted
certificates. `http_desc.tls` / `websocket_desc.tls` (a `net_tls`) change
that, e.g. for a development server:

```c
.tls = {.ca_pem = dev_ca_pem}             // also trust this CA (PEM text)
.tls = {.insecure_skip_verify = true}     // trust anything: local dev only
```

Connections are only reused between requests with the same `tls`. The
browser build ignores it (the browser owns TLS).

## Errors

The terminal callback (`on_done`, `on_close`) gets a `const net_error *`,
NULL on success. `code` is for deciding what to do, `message` is the detail
for logs:

| Code | Meaning | Retry? |
| ---- | ------- | ------ |
| `NET_ERR_DNS` | the host name didn't resolve | after a while |
| `NET_ERR_CONNECT` | refused or unreachable | after a while |
| `NET_ERR_TLS` | TLS handshake or record failed | rarely |
| `NET_ERR_CERT` | certificate not accepted | no |
| `NET_ERR_TIMEOUT` | connect, idle or pong timeout | yes |
| `NET_ERR_CLOSED` | connection lost or closed early | yes |
| `NET_ERR_PROTOCOL` | the server broke HTTP/WebSocket rules | no |
| `NET_ERR_TOO_LARGE` | a message, line or head over its limit | no |
| `NET_ERR_NOMEM` | out of memory | no |

Freeing a handle reports nothing, so there is no "cancelled" code.

## WebSocket

```c
websocket *w = websocket_start(
   &(websocket_desc){
      .on_open = on_open,       // (websocket *, protocol, res, user_data)
      .on_message = on_message, // (websocket *, data, len, binary, user_data)
      .on_close = on_close,     // (websocket *, code, reason, err, user_data)
   },
   &(websocket_request){
      .url = "wss://example.com/socket",
      .protocols = (const char *[]){"chat", NULL},
   });

websocket_send_text(w, "hello", 5);   // thread-safe
websocket_close(w, WEBSOCKET_CLOSE_NORMAL, "bye");
```

- `on_close` is the one terminal callback: it runs exactly once, last,
  whether or not the connection opened. `err` is NULL after a clean close
  (including `websocket_close` before it opened) and says why otherwise;
  `code` is then usually `WEBSOCKET_CLOSE_ABNORMAL` (1006).
- `on_open` gets the subprotocol the server chose (`""` for none; one it
  wasn't offered fails the connection) and the handshake response for
  `http_header()`. A refused upgrade fails with `err->status` set (e.g. 403).
- `websocket_ping(w, data, len)` sends a ping (up to 125 bytes, e.g. a
  timestamp) and `on_pong` gets the payload back, for round-trip times. Not
  in the browser, which has no ping API.
- `websocket_buffered_amount()` is the bytes still queued, like the
  browser's `bufferedAmount`; with `max_send_buffer` set, `websocket_send_*`
  returns false rather than queue past it.
- Keepalive pings every 30 s by default (`ping_interval_ms = -1` turns it
  off); the connection fails if nothing is received for two intervals.
- Messages larger than `max_message_size` (default 16 MiB) close the
  connection with 1009.

## Server-Sent Events

A parser without I/O; feed it body bytes, e.g. from `http`'s `on_data`:

```c
event_source_parser p;
event_source_init(&p, &(event_source_desc){.on_event = on_event, .user_data = ctx});
event_source_feed(&p, data, len); // calls on_event(p, &ev, ud) per event
event_source_free(&p);
```

`ev` has `type` (`event:`, default `"message"`), `id`, `data` and `len`.
It is a parser, not the browser's `EventSource`: the request is an ordinary
`http_start` (POST, headers and a body work, as LLM APIs need) and
reconnecting is up to you. To resume, send `p.last_id` as `Last-Event-ID`
after waiting `p.retry_ms` (-1 if the server set none).

## Mailbox (`webc_mailbox.h`)

```c
static mailbox mb;
mailbox_init(&mb, &(mailbox_desc){.wake = wake_ui}); // wake optional

// any thread, e.g. a websocket on_message: copies data
mailbox_push(&mb, MSG_TEXT, conn_gen, data, len);

// the UI thread, each frame; m.data valid until the next pop
mailbox_msg m;
while (mailbox_pop(&mb, &m))
   if (m.id == conn_gen)
      handle(m.type, m.data, m.len);
```

Wakes fire on a push into an empty mailbox, so drain until `mailbox_pop`
returns false. Free the producers before `mailbox_free`.

## JSON (`webc_json.h`)

```c
json *root = json_parse(text, len);   // NULL if invalid; owns copies
const char *msg = json_str(json_get(json_get(root, "error"), "message"));
long long n = json_int(json_at(json_get(root, "items"), 0), -1);
json_free(root);

json_buf b = {0};                     // writer
json_buf_raw(&b, "{\"name\":");
json_buf_string(&b, name, strlen(name));
json_buf_raw(&b, "}");
if (!b.failed) websocket_send_text(w, b.data, b.len);
json_buf_free(&b);
```

Lookups take NULL and the wrong type, so they chain; `json_str` returns ""
and `json_num` / `json_int` a fallback. Numbers use '.' whatever the C locale.

## Phoenix Channels (`webc_phx.h`)

V2 JSON framing, `[join_ref, ref, topic, event, payload]`, for an Elixir
Phoenix server (`wss://host/socket/websocket?vsn=2.0.0`). No channel state:
the app owns refs, joins and the heartbeat.

```c
phx_msg m;
if (phx_parse(data, len, &m)) {          // m.topic, m.event, m.payload
   if (strcmp(phx_reply_status(&m), "ok") == 0)
      ... phx_reply_response(&m) ...
   phx_msg_free(&m);
}

json_buf b = {0};
phx_write(&b, "1", "1", "room:lobby", "phx_join", "{}");
```

## Layout

```
README.md, ROADMAP.md
Makefile            make (regenerate webc.h), make test / tsan / asan, check-h
webc.h              generated from net/ — never edit
webc_mailbox.h        mailbox
webc_json.h         JSON
webc_phx.h          Phoenix Channels framing
tests/              tests for the single-file headers
net/                the sources of webc.h:
  net.h               the public API: http, websocket and event_source
  net_internal.h      NET_INTERNAL: static in webc.h, extern for the tests
  net_sys.h/.c        mutexes, threads, monotonic clock, random bytes
  net_url.h/.c        http:// https:// ws:// wss:// URL parsing
  net_conn.h          the core: one TCP or TLS byte stream (internal)
  net_conn.c          picks the backend below
  net_conn_apple.c    Network.framework
  net_conn_unix.c     POSIX sockets + poll; libssl loaded at runtime
  net_conn_win32.c    Winsock + SChannel
  http.c              HTTP/1.1 client
  http_proto.h/.c     request building, response head, body decoding (no I/O)
  websocket.c                WebSocket client
  websocket_emscripten.c     the same API on the browser's WebSocket
  http_emscripten.c          http_* on the browser's fetch (EM_JS shim)
  websocket_proto.h/.c       RFC 6455 handshake, framing, SHA-1, base64 (no I/O)
  event_source.c               Server-Sent Events parser (no I/O)
  webc.manifest       singleh manifest: these files -> ../webc.h
  webc_preamble.h     the generated header's top comment and feature macros
  tests/              protocol, http and websocket tests; webc.h smoke test;
                      tls/ and web/ (see Tests); http_check / ws_check
                      for real servers by hand
```

In `net/`, only `net.h` is public. The core (`net_conn.h`) is a
blocking-style byte stream driven by one network thread, with
`net_conn_wake` / `net_conn_cancel` as the only calls other threads may make.

## Generating webc.h

`webc.h` is generated from `net/` with `tool/singleh`: run `make` here. Edit
the sources, never the generated header, and commit the regenerated header
with the change; `make check-h` fails if it is stale. The amalgamation is
described by `net/webc.manifest` and `net/webc_preamble.h`, which sets the
feature macros ahead of the hoisted system headers.

## Tests

`make test` runs everything (with `openssl` and `python3`, also
`net/tests/tls/`: `net_tls` against a local HTTPS server on each backend;
on macOS the POSIX backend uses Homebrew's OpenSSL or `NET_LIBSSL`): a smoke test of the generated `webc.h` (on macOS
also with `NET_BACKEND_UNIX`), the single-file header tests in `tests/`, then
`net/tests/` — the protocol tests and http/websocket against in-process servers on
127.0.0.1 (about 15 s, no outside network). With `emcc` and `node` on the
PATH it also builds `webc.h` for wasm and runs the browser backends under
node against a node server (`net/tests/web/`). `make tsan` and `make asan` run the native
tests under the sanitizers.

## Status

Imported from `~/dev/x/chat/src/net` (also used by the wobble client), with
the naming changes above applied; the API is no longer source-compatible
with those copies: `ws_*` → `websocket_*` and `sse_*` → `event_source_*`
(so the short names can't clash with an app's), `ws_connect(desc)` →
`websocket_start(desc, req)`, `http_start(desc, req)`, and the SSE callback
takes the parser. `webc_json.h`
and `webc_phx.h` are ported from wobble without `base.h`. See
[ROADMAP.md](ROADMAP.md) for the remaining interface changes and missing
features.
