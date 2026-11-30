# webc roadmap

## Purpose

webc (`webc/`: the single header `webc.h`, plus the
single-file `webc_mailbox.h`, `webc_json.h` and `webc_phx.h`) is the
networking half of a **native desktop/mobile client that replaces a
JavaScript app**. The UI is drawn natively (Raven, CUI, ImGui, sokol, ...)
and talks to remote web servers over HTTP, WebSocket and SSE, the way a
browser app uses `fetch`, `WebSocket` and `EventSource`.

That one sentence sets the scope:

- **Client only.** It makes requests; it never listens.
- **Cross-platform on the OS's stack.** Network.framework on Apple, POSIX +
  runtime-loaded libssl elsewhere on Unix, Winsock + SChannel on Windows,
  and (planned, section 7) the browser's own `WebSocket` and `fetch` under
  Emscripten, so one app builds for desktop and web. System certificate
  stores, no vendored TLS, no zlib, no GPL.
- **Fits any render loop by staying out of it.** Each request or connection
  runs on its own network thread and reports through callbacks. The library
  never owns the application's loop, never runs on the caller's thread and
  knows nothing about any UI toolkit.
- **Small.** About 4k lines. A feature earns its place only if a typical
  JS-replacement client needs it; the yardstick is what `fetch` and
  `WebSocket` give a browser app, not what curl or libuv offer.

The reference user is `~/dev/wobble` (Raven client, deployed, real users).

Packaging rule: every package is maintained directly as one file in `webc/`,
however large; a big one is divided into `// ==== name ====` sections. (The
multi-file `net/` sources that used to be amalgamated into `webc.h` were
folded into it: with the header written and maintained by Claude, the split
cost a second copy of everything and bought little.)

## Threading model (settled)

Callbacks run on a network thread. `*_free` may be called from any thread at
any time, including from inside a callback; it never blocks on I/O (the
thread is detached and is cancelled), only on a callback that is running at
that moment. So a callback that copies its data and hands it off keeps the UI
thread from ever stalling, even on a hung DNS lookup.

In the browser build (section 7) callbacks run on the browser's main thread
between frames instead; code that always hands off (below) is correct on
both.

Getting events onto the UI thread and waking a sleeping loop is **not** the
net library's job. It is a toolkit problem, and the same one every worker
thread has (file loads, SQLite queries, image decoding):

| Toolkit | Hand-off to the UI thread | Wake |
| ------- | ------------------------- | ---- |
| Raven   | `Rtask_post` (queue + wake built in) | included |
| CUI     | a mailbox (`webc_mailbox.h`) drained each frame | needs `cui_app_wake` (missing, see below) |
| GLFW / ImGui | a mailbox drained each frame | `glfwPostEmptyEvent` |
| sokol   | a mailbox drained each frame | continuous loop, or the platform's post-event |

wobble's whole integration is ~60 lines: callbacks copy into a block and
`Rtask_post` it; a generation counter (`conn_gen`) drops events from a
connection that has since been freed. That pattern is the documented way to
use webc.

### Decision: no poll mode in http/websocket

The `net-poll` branch (`.queued`, `.wake`, `http_poll`, `ws_poll`,
`net_queue.c`) is not merged into the protocols:

- It duplicates the toolkit's queue (for Raven, a queue in front of a queue).
- It is a second public API per protocol that grows with every feature:
  each new callback (`on_pong`, subprotocol on open, redirect info,
  `event_source_start`) would also need an event type, payload layout and tests in
  both modes.
- It adds rules the callback API doesn't have: poll and free from one
  thread, `wake` may free but not poll, edge-triggered wakes, body pieces
  merged but messages not, unbounded queue, preallocated last event.
- It only serves network threads; the frame-loop drain is wanted for any
  worker.

Instead:

- [x] **A standalone mailbox, `webc_mailbox.h`** (from `net_queue.c` on the
      `net-poll` branch, without the prealloc-last-event and merging):
      `mailbox_init(&mb, &(mailbox_desc){.wake = fn})`,
      `mailbox_push(&mb, type, id, data, len)` from any thread,
      `mailbox_pop(&mb, &msg)` on the UI thread, `mailbox_free`. `id` is for
      the connection generation. No dependency on net or base.
- [x] **README: "Threads and render loops"**: the Raven
      (`Rtask_post`) and mailbox recipes and the generation-counter trick.
- [ ] Delete the `net-poll` branch (kept for now as reference).

### Outside this library

- [ ] **CUI: a thread-safe `cui_app_wake(cui_app *)`.** CUI only has
      `cui_request_wakeup(seconds)`, a timer, so an event-driven CUI app
      sleeps until the next input while network events wait. The Cocoa
      backend already posts a wake event internally
      (`cui_app_cocoa.m:212`); expose it, and add `PostMessage` on Win32 and
      an eventfd/pipe write on X11/Wayland.

## 0. Setup

- [x] Own directory: `webc/net/` (sources), `webc/net/tests/` (was
      `lib/net_test`), `webc/webc.h` generated; one `README.md` and this
      roadmap at `webc/`.
- [x] `webc.manifest` and `webc_preamble.h` imported from `~/dev/x/chat`,
      paths for `webc/`; `make` in `webc/` builds `tool/singleh` and
      regenerates `webc.h`; `make check-h` fails when it is stale.
- [x] `net/tests/webc_test.c`: builds against the generated `webc.h` (both
      backends on macOS) to catch amalgamation breakage.
- [x] `make test` / `tsan` / `asan` in `webc/` run everything.
- [x] Import the rest from `~/dev/x/chat` if still useful: `http_check.c`,
      `ws_check.c` (live-network checks); fold `HTTP_H.md` / `WS_H.md` into
      `README.md` (see section 6). (Ported to the current API in
      `net/tests/`; `make -C net/tests check-live` runs them against real
      servers, and they pass on macOS.)
- [x] Hook `make -C webc check-h test` into the repo's top-level build/CI.
      (`make test` at the top runs `lib` and webc's tests; there is no CI
      config in the repo yet.)
- [x] `WEBC_VERSION`; default User-Agent `webc/<version>` instead of `net/1`
      (`http_proto.c:51`). (`0.1.0`, in `net.h`.)
- [ ] Port wobble to the current API (`ws_connect(desc)` →
      `websocket_start(desc, req)`) once the interface below settles, and keep it
      building against `webc.h`. With the browser backend (section 7) its
      `transport.h` shrinks to a ~30-line wrapper over `websocket_*` with no
      `#ifdef`s, and `transport_native.c` / `transport_web.c` go away.

## Single-file companions

- [x] `webc_json.h`, ported from wobble's `json.c` without `base.h`: a
      malloc'd tree freed with `json_free`, `const char *` + length strings,
      `json_get` / `json_at` / `json_str` / `json_num` / `json_int` /
      `json_bool` that chain through NULL, and a `json_buf` writer.
      Numbers are locale-independent (wobble's used `strtod` as is).
- [x] `webc_phx.h`, ported from wobble's `phx.c`: `phx_parse` /
      `phx_msg_free`, `phx_write` into a `json_buf`, reply status/response.
- [x] Tests in `webc/tests/` (json, phx, mailbox under threads).
- [ ] Port wobble from its own `json.c` / `phx.c` to these (or keep a thin
      `base.h` adapter there if the arena/`string` style is preferred).
- [ ] `json`: decide whether a strict mode is worth it (today leading zeros
      such as `01` are accepted, as in wobble).

## 1. Interface (before more depends on it)

### Naming rules (done, keep)

| Kind                                               | Create / destroy     |
| -------------------------------------------------- | -------------------- |
| Background handle (heap, runs on a network thread) | `X_start` / `X_free` |
| Embedded value (no I/O, caller-owned storage)      | `X_init` / `X_free`  |

- `X_start(how, what)`: a reusable `_desc` (timeouts, callbacks; NULL for
  the defaults) and a `_request` (the target). Responses are `_response`.
- Callbacks take the handle first and `user_data` last.
- Protocol actions are separate from lifetime: `websocket_close` sends a close
  frame, `websocket_free` releases the handle.
- **Every background object has exactly one terminal callback, and it
  carries the error.**
- Shared desc fields have the same names in http and websocket.

Done: `websocket_start`, the `_desc` / `_request` split for http and websocket, the SSE
callback takes the parser.

### Error codes

- [x] Errors are strings only, so a UI can't choose a message or decide
      whether to reconnect. Add:

      ```c
      typedef struct {
         int code;          // NET_OK (0), NET_ERR_DNS, ...
         char message[256]; // detail, "" on success
      } net_error;
      ```

      Codes: `NET_ERR_DNS`, `_CONNECT`, `_TLS`, `_CERT`, `_TIMEOUT`,
      `_CLOSED`, `_PROTOCOL`, `_TOO_LARGE`, `_NOMEM`. Rename the internal
      `net_conn` results (`NET_AGAIN`, `NET_ERR`, `NET_EOF`) to `NET_CONN_*`
      so they don't read as public codes.
      Done, with two changes: `_CLOSED` (connection lost or closed early, the
      main "reconnect" case) was added, and `_CANCELLED` stayed internal
      (`net_conn.h`), since `*_free` reports nothing and `websocket_close`
      before open is a clean close. Each backend sets the code where it sets
      the message (`NET_CONN_FAIL`); `net_conn_code()` reads it.
- [x] `http on_done(h, const net_error *err, ud)`, `err` NULL on success.
- [x] **WS: fold `on_error` into `on_close(w, code, reason, const net_error
      *err)`.** wobble has to dedupe error-then-close by hand
      (`report_close`); one terminal callback removes that.

### Buffered HTTP responses

Most UI requests are "GET this JSON". `fetch()` hands back the whole body;
webc should too, without a blocking call.

- [x] When `on_data` is NULL the body is collected (up to `max_body_size`,
      default 64 MiB; beyond that fails with `NET_ERR_TOO_LARGE`, never
      truncates) and delivered with the terminal callback. `http_response`
      gains `body` / `body_len` (NUL-terminated), and `on_done` receives the
      response so status, headers and body arrive together:
      `on_done(h, const http_response *res, const net_error *err, ud)`.
- [x] Response headers are only valid during `on_response`; in buffered mode
      they are kept with the response and valid during `on_done`.
      (Done for both modes: the head is copied once, so `on_done` always has
      status and headers when a head arrived; `res` is NULL otherwise. The
      body is only set on success.)
- [x] Expose HTTP version and reason phrase in `http_response` (cheap).

### Symbol visibility

- [x] Internal functions are marked `NET_INTERNAL` (`net/net_internal.h`):
      `static` in `webc.h`, extern in the multi-file build so the tests reach
      the protocol code. `webc.h` exports only the functions in `net.h` (12 now);
      every public name starts with `http`, `websocket`, `event_source` or
      `net` (`NET_BACKEND_UNIX`, `NET_LIBSSL`).
- [x] `net/` folded into `webc.h`: internals are plain `static` (no
      `NET_INTERNAL`), the tests include `webc.h` with `WEBC_IMPLEMENTATION`,
      and the browser build fences out what it doesn't use instead of
      marking it unused.

### Smaller fixes

- [x] `net_url` path is fixed at 2048 bytes (`net_url.h:17`); long GET query
      strings fail as "bad URL". Allocate it. (`net_url_free`,
      `net_url_string`; the request heads are sized to fit too.)
- [x] Caller-supplied `Host`, `Content-Length` or `Connection` headers are
      sent twice. Let the caller's value replace the library's (or reject).
      `Host` replaces ours (and is dropped on a cross-origin redirect);
      `Content-Length`, `Transfer-Encoding` and `Connection` are dropped,
      as a browser drops forbidden headers. The WebSocket handshake keeps
      its own `Upgrade`, `Connection` and `Sec-WebSocket-*`.
- [x] WS `on_open` reports the negotiated `Sec-WebSocket-Protocol` and the
      handshake response headers; a refused upgrade reports its HTTP status
      instead of burying it in the error string.
      `on_open(w, protocol, const http_response *res, ud)`; `net_error`
      gained `status`. A protocol that wasn't offered now fails the
      handshake (RFC 6455 4.1, as browsers do).

## 2. HTTP features

- [x] **Redirects**, on by default like `fetch`: 301/302/303/307/308 with
      `max_redirects` (default 5, -1 = off, since 0 is "default" in every
      desc); 303 (and 301/302 from POST) become GET; drop `Authorization` /
      `Cookie` cross-origin; https → http refused. `res->url` is the final
      URL; Location is resolved by `net_url_resolve` (RFC 3986).
- [x] **Total request timeout** (`timeout_ms`, 0 = none) alongside connect
      and idle. (Also in the browser backend: `setTimeout` + abort.)
- [x] **Per-host concurrency limit** (default 6, like browsers): further
      requests to the same host wait for a slot. Without it, a screen that
      loads 40 avatars starts 40 threads and 40 TLS handshakes.
- [x] **Keep-alive / connection reuse**, after the limit: a small pool keyed
      by (host, port, tls) with idle eviction, replacing the hard-coded
      `Connection: close` (`http_proto.c:54`). The one bigger feature that
      earns its complexity for desktop clients; keep it internal and small.
      Done in `http.c` (~200 lines): one global table under a static lock;
      a slot is held from start to the end of the body, so connections per
      host stay within the limit; the wait honours `timeout_ms` and
      `http_free`; idle connections expire after 30 s (lazily, no thread)
      and are checked before reuse; idempotent requests retry once on a
      reused connection that fails before any answer. The limit is a
      compile-time `NET_MAX_PER_HOST`, not a desc field, since it is global.
- [x] **Cancellable DNS** on Unix and Windows. `getaddrinfo` ignores the
      deadline and `net_conn_cancel`. `*_free` already doesn't block on it,
      so this is about timeouts being honoured and threads not lingering:
      resolve on a helper thread and abandon it, or `getaddrinfo_a` (glibc)
      / `GetAddrInfoExW` with cancel. Network.framework already handles it.
      Done: a helper thread with a shared, refcounted job; the network thread
      polls its pipe (Unix) or loopback socket (Windows) with the wake-up,
      so the connect deadline, `timeout_ms` and `http_free` all apply. IP
      literals skip the thread. Tested on Unix with a `NET_TEST_HOOKS` hang;
      Windows compile-checked.
- [x] URL helper: percent-encoding for building query strings. Keep
      rejecting userinfo (`user:pass@`) and document it. (`net_url_encode`,
      snprintf-style; userinfo documented in `net.h`.)
- [ ] Later, if an app needs it: streaming request body (`on_send` pull
      callback) for uploads that don't fit in memory.

## 3. TLS options

A `.tls` sub-struct shared by `http_desc` and `websocket_desc`:

- [x] `insecure_skip_verify` for localhost / self-signed development. Loud
      name, off by default.
- [x] Custom CA (PEM string) in addition to the system store: Unix loads
      bundles already; Apple via `sec_protocol_options_set_verify_block`;
      Windows via manual chain verification. (`net_tls.ca_pem`. Unix: the
      PEM into the context's X509_STORE; Apple: anchors added to the
      trust, system ones kept; Windows: manual validation, the system
      chain first, then the CA as exclusive root, SSL policy for the host;
      needs `crypt32`. Tested on Apple and Unix against a local HTTPS
      server; the Windows code is compile-checked only. The pool keys on
      the TLS options too.)

## 4. WebSocket features

- [x] **Send backpressure**: `websocket_buffered_amount()` (as in the browser) and a
      `max_send_buffer` above which `websocket_send_*` returns false. The outgoing
      queue is unbounded today. (0 = no limit, the default. The amount
      includes frame headers and pings/pongs queued by the library.)
- [x] `websocket_ping()` and `on_pong` (RTT for games). (Not in the
      browser: `websocket_ping` returns false there.)
- [x] Distinguish the close code/reason we sent from the one received.
      Decided without a new parameter, and documented on `on_close`: it
      reports the peer's close frame whenever one arrived (after
      `websocket_close`, the peer's answer), and our own code only when
      none did. The app knows what it sent.

## 5. SSE features

- [x] Report `id:` in the event callback and `retry:` to the caller
      (dropped today, `event_source.c:75`), so an app can reconnect with
      `Last-Event-ID`. The callback takes an `event_source_event`
      (`type`, `id`, `data`, `len`); the parser keeps `last_id` (it carries
      over between events, per the spec) and `retry_ms`.

## 6. Library-wide

- [x] Allocator macros for the single header (`NET_MALLOC` / `NET_REALLOC`
      / `NET_FREE`). (`net_internal.h`; `webc_alloc_test` checks they see
      every allocation.)
- [x] Set a modest network-thread stack size instead of the platform
      default (one thread per request). 256 KiB (`NET_THREAD_STACK`);
      the tests, TLS included, pass under ASan and TSan with it.
- [ ] Optional logging hook for connection and TLS diagnostics.
- [x] Merge `HTTP_H.md` / `WS_H.md` into this directory's README once the
      interface settles. (What still holds: the libssl table, the design
      decisions and where it has run. The rest was the old API and plan.)

## 7. Browser (Emscripten)

The point of webc is replacing JavaScript apps, and the toolkits it serves
(Raven, sokol) already build for the web; wobble ships a web build today. So
the same `http_*` / `websocket_*` code should build for the browser, on the
browser's own `WebSocket` and `fetch`, instead of each app writing its own
transport layer.

### Decision: a backend in webc, not a `webc_transport.h`

wobble's `transport.h` (`transport_native.c` on webc, `transport_web.c` on
`emscripten/websocket.h`) proves the idea but is wobble's protocol, not a
general interface: `transport_connect` appends the Phoenix socket path, drops
binary messages, folds error into close and has no headers, subprotocols or
close codes. Lifting it into webc would be a second WebSocket API beside
`websocket_*` that every feature has to be added to twice.

Instead `websocket_*` and `http_*` get a browser implementation selected by
`__EMSCRIPTEN__`, and app-level wrappers like wobble's stay in the app.

### How net.h maps onto the browser

WebSocket vs the browser's `WebSocket`:

| Browser | net.h | |
| ------- | ----- | - |
| `new WebSocket(url, protocols)` | `websocket_start(desc, &{url, protocols})` | ✓ |
| `onopen` | `on_open` | ✓ |
| `onmessage` (string / ArrayBuffer) | `on_message(data, len, binary)` | ✓ |
| `onerror` (no detail), then `onclose` | `on_close(code, reason, err)` | ✓ folded (section 1); the browser's onerror says nothing, so `err` is synthesised |
| `onclose(code, reason, wasClean)` | `on_close(code, reason, err)` | ✓ `err == NULL` is `wasClean` |
| `send()` / `close(code, reason)` | `websocket_send_*` / `websocket_close` | ✓ both refuse before open |
| `protocol` (negotiated) | `on_open`'s `protocol` | ✓ |
| `bufferedAmount` | `websocket_buffered_amount()` | ✓ |
| `readyState` | missing | small; add `websocket_state()` if wanted |
| — | `headers`, `ping_interval_ms`, `max_message_size` | native only: browsers allow no handshake headers |

HTTP vs `fetch`:

| fetch | net.h | |
| ----- | ----- | - |
| `fetch(url, {method, headers, body})` | `http_start(desc, &{url, method, headers, body})` | ✓ |
| rejects only on network error; 404 resolves | `on_done(err)`; non-2xx is not an error | ✓ |
| `AbortController` | `http_free` | ✓ |
| `response.body` stream | `on_data` | ✓ (see the streaming caveat below) |
| `response.text()` / `.json()` | no `on_data`: `res->body` in `on_done` | ✓ (`.json()` via `webc_json.h`) |
| follows redirects by default | same (`max_redirects`) | ✓ |
| `status`, `statusText`, `url`, `headers.get()` | `status`, `reason`, `url`, `http_header()` | ✓ |
| no timeout by default | connect / idle timeouts | native extra |
| forbidden headers (`Host`, `Cookie`, `User-Agent`, ...), CORS | anything goes, no CORS | native only |

SSE vs `EventSource`: deliberately different. `EventSource` is GET-only,
can't set headers and reconnects on its own; webc's `event_source_parser` is
fed from an `http` request, which is what LLM APIs need (POST, a body, an
`Authorization` header). The docs should say it is a parser, not
EventSource. On the web it works unchanged on top of the browser `http`
backend, provided streaming works (below).

### The portable subset (README, once the backend exists)

- **Always hand callbacks to the UI thread** (`Rtask_post` or the mailbox).
  On the web they already run on the main thread, so touching the UI
  directly would work there and race natively. `webc_mailbox.h`'s pthread
  mutex works in a single-threaded Emscripten build.
- **No custom WebSocket handshake headers**: authenticate with a query
  parameter or a subprotocol, as browser apps do.
- **No forbidden request headers** (`Host`, `Cookie`, `User-Agent`,
  `Content-Length`, `Connection`, ...); the browser drops or rejects them.
- **CORS**: the web build needs the server to allow its origin; the native
  app doesn't. A deployment matter, not an API one.
- Timeouts, ping interval, `max_message_size` and TLS options are ignored
  on the web (the browser owns them).

### Tasks

- [x] **`net/websocket_emscripten.c`** on `emscripten/websocket.h`, picked
      by the manifest under `__EMSCRIPTEN__` instead of `websocket.c` and the
      native core (`net_conn*`, `net_sys`, `websocket_proto`). Start from
      wobble's `transport_web.c`. Done: `websocket.c`, `http.c` and the
      `net_conn` core are `#ifndef __EMSCRIPTEN__`; the pure protocol files
      still compile, and the preamble marks internal functions unused there.
      `http_header` moved to `http_proto.c` so both builds have it.
      - `createOnMainThread = true`; callbacks run on the main thread.
      - Text frames arrive NUL-terminated (`numBytes` counts the NUL).
      - `emscripten_websocket_send_utf8_text` wants a C string: copy and
        terminate; binary via `emscripten_websocket_send_binary`.
      - The browser hides failure causes: map close 1006 with no reason to
        "couldn't reach the server"; onerror only flags it.
      - `websocket_free`: close, then `emscripten_websocket_delete`, which
        drops the handlers so no callback runs afterwards (the same
        guarantee as native).
      - Subprotocols via `attrs.protocols` (comma-separated); `headers` are
        ignored (documented), not an error.
- [x] **`net/http_emscripten.c`**, harder because of streaming:
      - `emscripten_fetch` gives the whole body well (buffered mode maps to
        `response.arrayBuffer()`), status, and headers via
        `emscripten_fetch_get_response_headers` (CORS limits which are
        visible).
      - Streaming is the risk: `EMSCRIPTEN_FETCH_STREAM_DATA` has
        historically been limited (XHR-based, not every browser). The robust
        route is a small `EM_JS` shim on JS `fetch` + a `ReadableStream`
        reader calling back into C for `on_response` / `on_data` /
        `on_done`, with an `AbortController` for `http_free`. **Prototype
        this first**; SSE and LLM token streams depend on it.
        Done that way: `EM_JS` works under `-std=c11 -Wpedantic` (unlike
        `EM_ASM`), so the shim lives in `webc.h` and needs no extra link
        flags; it calls back into `EMSCRIPTEN_KEEPALIVE`
        `http_emscripten_*` functions. Tested under node's fetch, which is
        the same WHATWG API; a real-browser run is still to do.
      - Redirects: the browser follows them, as native does (section 2);
        `max_redirects = -1` maps to `redirect: "manual"`.
      - Forbidden headers silently dropped by the browser; document.
- [x] Build the browser variant in `make test` when `emcc` is available: at
      least compile `webc.h` for wasm, and a websocket echo test under node
      or a headless browser later. (`net/tests/web/`: echo, subprotocol,
      binary, close from a callback, refused, close before open; node 22+
      has a global `WebSocket`.)
- [ ] Port wobble's web build to the backend (drop `transport_web.c`).
- [ ] If more than one Phoenix app appears, a `phx_socket_url(server, buf,
      cap)` helper in `webc_phx.h` (the path wobble's transport appends).

## Not planned

Each of these either belongs to the application or toolkit, or turns webc
into curl or libuv:

- **Poll mode / built-in event queues** in http or websocket: see the decision
  above; use `Rtask_post` or the mailbox.
- **An event loop or reactor**, or running I/O on the caller's thread.
- **A `webc_transport.h`** (wobble's `transport.h` generalised): a second
  WebSocket API; the browser backend for `websocket_*` covers it (section
  7).
- **Browser `EventSource`** behind `event_source_*`: the parser over `http`
  is more capable (POST, headers) and works on the web too.
- **Blocking `http_fetch`**: wrong on a UI thread, and buffered responses
  cover the "whole body" case. Revisit only for a CLI user.
- **Auto-reconnect** in websocket or an EventSource-style `event_source_start`: ~20 lines of
  app code, and backoff/resume policy differs per app.
- **An `http_client` object**: only if keep-alive ends up needing shared
  state the desc can't carry.
- **Proxy support** (HTTP CONNECT, `HTTPS_PROXY`): Network.framework uses the
  system proxy already; add only if a real user hits it elsewhere.
- **Certificate pinning, client certificates**: real work in three backends,
  no current user.
- **Happy Eyeballs / parallel IPv4+IPv6 connect.**
- **gzip/deflate, permessage-deflate** (need zlib; so never send
  `Accept-Encoding`), **cookie jar**, **HTTP/2, HTTP/3**, **servers**.

## Suggested order

Browser parity first: the items that make native behave like `fetch` /
`WebSocket` by default, so code written once works on both.

1. CUI `cui_app_wake` (upstream: CUI is vendored in `base_cui/deps/CUI`)
2. ~~Error codes and the single terminal callback (http + websocket)~~ done
3. ~~Buffered responses~~ done
4. ~~Redirects~~ done
5. ~~Negotiated subprotocol on open, `websocket_buffered_amount`~~ done
6. ~~Browser WebSocket backend~~ done; port wobble (native and web) to
   `websocket_*` (wobble's repo, not done here)
7. ~~Prototype browser HTTP streaming (`EM_JS` fetch shim), then the browser
   HTTP backend~~ done
8. ~~Total timeout, smaller fixes~~ done
9. ~~Per-host limit, then keep-alive~~ done
10. ~~SSE id/retry, TLS options~~ done
11. The rest as needed
