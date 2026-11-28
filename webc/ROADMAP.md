# webc roadmap

## Purpose

webc (`webc/`: the generated single header `webc.h` from `net/`, plus the
single-file `webc_mailbox.h`, `webc_json.h` and `webc_phx.h`) is the
networking half of a **native desktop/mobile client that replaces a
JavaScript app**. The UI is drawn natively (Raven, CUI, ImGui, sokol, ...)
and talks to remote web servers over HTTP, WebSocket and SSE, the way a
browser app uses `fetch`, `WebSocket` and `EventSource`.

That one sentence sets the scope:

- **Client only.** It makes requests; it never listens.
- **Cross-platform on the OS's stack.** Network.framework on Apple, POSIX +
  runtime-loaded libssl elsewhere on Unix, Winsock + SChannel on Windows.
  System certificate stores, no vendored TLS, no zlib, no GPL.
- **Fits any render loop by staying out of it.** Each request or connection
  runs on its own network thread and reports through callbacks. The library
  never owns the application's loop, never runs on the caller's thread and
  knows nothing about any UI toolkit.
- **Small.** About 4k lines. A feature earns its place only if a typical
  JS-replacement client needs it; the yardstick is what `fetch` and
  `WebSocket` give a browser app, not what curl or libuv offer.

The reference user is `~/dev/wobble` (Raven client, deployed, real users).

Packaging rule: a package that needs many files (platform backends, protocol
code kept apart from I/O) lives in a directory and is amalgamated with
`tool/singleh`; a small one is maintained directly as one file in `webc/`.

## Threading model (settled)

Callbacks run on a network thread. `*_free` may be called from any thread at
any time, including from inside a callback; it never blocks on I/O (the
thread is detached and is cancelled), only on a callback that is running at
that moment. So a callback that copies its data and hands it off keeps the UI
thread from ever stalling, even on a hung DNS lookup.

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
- [ ] Import the rest from `~/dev/x/chat` if still useful: `http_check.c`,
      `ws_check.c` (live-network checks); fold `HTTP_H.md` / `WS_H.md` into
      `README.md` (see section 6).
- [ ] Hook `make -C webc check-h test` into the repo's top-level build/CI.
- [ ] `WEBC_VERSION`; default User-Agent `webc/<version>` instead of `net/1`
      (`http_proto.c:51`).
- [ ] Port wobble to the current API (`ws_connect(desc)` →
      `websocket_start(desc, req)`) once the interface below settles, and keep it
      building against `webc.h`.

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

- [ ] Errors are strings only, so a UI can't choose a message or decide
      whether to reconnect. Add:

      ```c
      typedef struct {
         int code;          // NET_OK (0), NET_ERR_DNS, ...
         char message[256]; // detail, "" on success
      } net_error;
      ```

      Codes: `NET_ERR_DNS`, `_CONNECT`, `_TLS`, `_CERT`, `_TIMEOUT`,
      `_CANCELLED`, `_PROTOCOL`, `_TOO_LARGE`, `_NOMEM`. Rename the internal
      `net_conn` results (`NET_AGAIN`, `NET_ERR`, `NET_EOF`) to `NET_CONN_*`
      so they don't read as public codes.
- [ ] `http on_done(h, const net_error *err, ud)`, `err` NULL on success.
- [ ] **WS: fold `on_error` into `on_close(w, code, reason, const net_error
      *err)`.** wobble has to dedupe error-then-close by hand
      (`report_close`); one terminal callback removes that.

### Buffered HTTP responses

Most UI requests are "GET this JSON". `fetch()` hands back the whole body;
webc should too, without a blocking call.

- [ ] When `on_data` is NULL the body is collected (up to `max_body_size`,
      default 64 MiB; beyond that fails with `NET_ERR_TOO_LARGE`, never
      truncates) and delivered with the terminal callback. `http_response`
      gains `body` / `body_len` (NUL-terminated), and `on_done` receives the
      response so status, headers and body arrive together:
      `on_done(h, const http_response *res, const net_error *err, ud)`.
- [ ] Response headers are only valid during `on_response`; in buffered mode
      they are kept with the response and valid during `on_done`.
- [ ] Expose HTTP version and reason phrase in `http_response` (cheap).

### Symbol visibility

- [ ] Internal symbols leak from the amalgamation (`net_conn_*`,
      `net_url_*`, `net_mutex_*`, `net_strv_*`, `websocket_sha1`,
      `websocket_base64_encode`, `websocket_frame_encode`, `http_build_request`,
      `http_parse_head`, ...). Mark them `NET_INTERNAL`: `static` in the
      single header, `extern` in the multi-file build so the tests still
      reach the `*_proto` code.

### Smaller fixes

- [ ] `net_url` path is fixed at 2048 bytes (`net_url.h:17`); long GET query
      strings fail as "bad URL". Allocate it.
- [ ] Caller-supplied `Host`, `Content-Length` or `Connection` headers are
      sent twice. Let the caller's value replace the library's (or reject).
- [ ] WS `on_open` reports the negotiated `Sec-WebSocket-Protocol` and the
      handshake response headers; a refused upgrade reports its HTTP status
      instead of burying it in the error string.

## 2. HTTP features

- [ ] **Redirects**, on by default like `fetch`: 301/302/303/307/308 with
      `max_redirects` (default 5, 0 = off); 303 (and 301/302 from POST)
      become GET; drop `Authorization` / `Cookie` cross-origin; https → http
      refused.
- [ ] **Total request timeout** (`timeout_ms`, 0 = none) alongside connect
      and idle.
- [ ] **Per-host concurrency limit** (default 6, like browsers): further
      requests to the same host wait for a slot. Without it, a screen that
      loads 40 avatars starts 40 threads and 40 TLS handshakes.
- [ ] **Keep-alive / connection reuse**, after the limit: a small pool keyed
      by (host, port, tls) with idle eviction, replacing the hard-coded
      `Connection: close` (`http_proto.c:54`). The one bigger feature that
      earns its complexity for desktop clients; keep it internal and small.
- [ ] **Cancellable DNS** on Unix and Windows. `getaddrinfo` ignores the
      deadline and `net_conn_cancel`. `*_free` already doesn't block on it,
      so this is about timeouts being honoured and threads not lingering:
      resolve on a helper thread and abandon it, or `getaddrinfo_a` (glibc)
      / `GetAddrInfoExW` with cancel. Network.framework already handles it.
- [ ] URL helper: percent-encoding for building query strings. Keep
      rejecting userinfo (`user:pass@`) and document it.
- [ ] Later, if an app needs it: streaming request body (`on_send` pull
      callback) for uploads that don't fit in memory.

## 3. TLS options

A `.tls` sub-struct shared by `http_desc` and `websocket_desc`:

- [ ] `insecure_skip_verify` for localhost / self-signed development. Loud
      name, off by default.
- [ ] Custom CA (PEM string) in addition to the system store: Unix loads
      bundles already; Apple via `sec_protocol_options_set_verify_block`;
      Windows via manual chain verification.

## 4. WebSocket features

- [ ] **Send backpressure**: `websocket_buffered_amount()` (as in the browser) and a
      `max_send_buffer` above which `websocket_send_*` returns false. The outgoing
      queue is unbounded today.
- [ ] `websocket_ping()` and `on_pong` (RTT for games).
- [ ] Distinguish the close code/reason we sent from the one received.

## 5. SSE features

- [ ] Report `id:` in the event callback and `retry:` to the caller
      (dropped today, `event_source.c:75`), so an app can reconnect with
      `Last-Event-ID`.

## 6. Library-wide

- [ ] Allocator macros for the single header (`NET_MALLOC` / `NET_REALLOC`
      / `NET_FREE`).
- [ ] Set a modest network-thread stack size instead of the platform
      default (one thread per request).
- [ ] Optional logging hook for connection and TLS diagnostics.
- [ ] Merge `HTTP_H.md` / `WS_H.md` into this directory's README once the
      interface settles.

## Not planned

Each of these either belongs to the application or toolkit, or turns webc
into curl or libuv:

- **Poll mode / built-in event queues** in http or websocket: see the decision
  above; use `Rtask_post` or the mailbox.
- **An event loop or reactor**, or running I/O on the caller's thread.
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

1. CUI `cui_app_wake`
2. Error codes and the single terminal callback (http + websocket)
3. Buffered responses
4. Setup: single header, static internals, port wobble
5. Redirects, total timeout, smaller fixes
6. Per-host limit, then keep-alive
7. WS backpressure, SSE id/retry, TLS options
8. The rest as needed
