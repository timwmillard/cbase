/* net.h — the public API of webc (the net library): an HTTP/1.1 client with
 * streamed bodies, a WebSocket client (RFC 6455) and a Server-Sent Events
 * parser, on the operating system's TLS. Everything else in src/net is
 * internal.
 *
 * The clients are built on the net core (net_conn.h): Network.framework on
 * Apple, POSIX sockets + the system libssl loaded at runtime on other Unix,
 * Winsock + SChannel on Windows; in the browser, on its WebSocket and fetch.
 * See README.md.
 *
 * Each object is configured sokol-style: fill a *_desc struct with
 * designated initialisers and pass it to the constructor. Zero fields take
 * their defaults, and the desc is copied, so a compound literal is fine.
 *
 * Naming: background handles (heap, run on a network thread) are X_start /
 * X_free; values the caller embeds are X_init / X_free. A struct describing
 * a message is named for it (http_request, http_response); one configuring
 * an object is a _desc.
 */

#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stddef.h>

#define WEBC_VERSION "0.1.0" // also the default User-Agent: webc/0.1.0

/* Errors ---------------------------------------------------------------- */

// Why a request or connection failed, passed to the terminal callback (NULL
// there on success). code is for deciding what to do (show which message,
// whether to retry); message is the detail, for logs.
enum {
   NET_OK = 0,
   NET_ERR_DNS,       // the host name didn't resolve
   NET_ERR_CONNECT,   // no connection: refused, unreachable
   NET_ERR_TLS,       // the TLS handshake or a TLS record failed
   NET_ERR_CERT,      // the server's certificate was not accepted
   NET_ERR_TIMEOUT,   // a connect, idle or pong timeout passed
   NET_ERR_CLOSED,    // the connection was lost or closed early
   NET_ERR_PROTOCOL,  // the server broke HTTP or WebSocket rules
   NET_ERR_TOO_LARGE, // a message, line or body over its limit
   NET_ERR_NOMEM,     // out of memory
};

typedef struct {
   int code;          // NET_ERR_*
   int status;        // the HTTP status of a refused WebSocket upgrade, or 0
   char message[256]; // the detail, e.g. "connect to example.com:443: ..."
} net_error;

/* URLs ------------------------------------------------------------------ */

// URLs are http://, https://, ws:// or wss://, with a host and optional
// port, path and query. user:pass@ is refused (send an Authorization
// header instead) and the #fragment is dropped.

// Percent-encodes in[0..len) for a query value or path segment: letters,
// digits and - . _ ~ stay, every other byte becomes %XX (space is %20).
// Writes at most cap bytes, NUL-terminated when cap > 0, and returns the
// full length, like snprintf: encode into a buffer of the result + 1.
//
//    char q[256];
//    net_url_encode(term, strlen(term), q, sizeof(q));
//    snprintf(url, sizeof(url), "https://api.example.com/search?q=%s", q);
size_t net_url_encode(const char *in, size_t len, char *out, size_t cap);

/* TLS ------------------------------------------------------------------- */

// For https:// and wss://, in http_desc.tls and websocket_desc.tls. Zero
// is the default: the system's trusted certificates only. Ignored in the
// browser, which owns TLS.
typedef struct {
   // Accept any certificate: self-signed, expired, another host's. Only for
   // local development; it removes TLS's protection against impostors.
   bool insecure_skip_verify;
   // Certificates to trust as well as the system's (one or more in PEM,
   // NUL-terminated), e.g. a development or company CA. Copied. NULL: none.
   const char *ca_pem;
} net_tls;

/* HTTP ------------------------------------------------------------------ */

typedef struct http http;

// A response head (also a WebSocket handshake's, in on_open).

typedef struct {
   const char *url;     // the URL that answered, after any redirects
   int status;
   int version;         // 10 or 11: HTTP/1.0 or HTTP/1.1
   const char *reason;  // the reason phrase ("Not Found"), may be ""
   const char *headers; // the raw header lines, "Name: value\r\n" each
   size_t headers_len;
   // Buffered mode (no on_data), in on_done after success: the whole body,
   // NUL-terminated ("" when empty). NULL otherwise.
   const char *body;
   size_t body_len;
} http_response;

// What to send.
typedef struct {
   const char *url;            // http:// or https://
   const char *method;         // NULL: GET, or POST when there is a body
   const char *const *headers; // "Name: value", NULL-terminated
   const void *body;           // sent with Content-Length when not NULL
   size_t body_len;
} http_request;

// How to send it; one desc can serve many requests.
typedef struct {
   int connect_timeout_ms; // 0 = default (10 s)
   int idle_timeout_ms;    // 0 = default (120 s), -1 = none
   int timeout_ms;         // the whole request, redirects included; 0 = none
   size_t max_body_size;   // buffered mode: 0 = default (64 MiB)
   // Redirects (301, 302, 303, 307, 308) are followed like fetch does: 303,
   // and 301 / 302 after a POST, become a GET without the body;
   // Authorization and Cookie are not sent to another origin; https -> http
   // fails. Only the final response reaches the callbacks.
   int max_redirects; // 0 = default (5), -1 = don't follow
   net_tls tls;

   // Run on a network thread: on_response once the head arrives, on_data for
   // each piece of the body, and on_done exactly once, last. A non-2xx status
   // is not an error; err is NULL on success. All optional.
   //
   // Without on_data the body is buffered, like fetch's response.text():
   // on_done gets it in res->body. A body over max_body_size fails with
   // NET_ERR_TOO_LARGE; it is never truncated.
   //
   // on_done's res is NULL if no response head arrived; otherwise its status
   // and headers are valid during the call, also after an error.
   void (*on_response)(http *h, const http_response *res, void *user_data);
   void (*on_data)(http *h, const char *data, size_t len, void *user_data);
   void (*on_done)(http *h, const http_response *res, const net_error *err,
                   void *user_data);
   void *user_data;
} http_desc;

//    http *h = http_start(
//       &(http_desc){.on_done = on_done, .user_data = ctx}, // buffered
//       &(http_request){.url = "https://example.com/data.json"});
//
// Sends the request on a new network thread and returns at once. desc may be
// NULL for the defaults (and no callbacks); both are copied. NULL only for a
// missing or bad URL or out of memory.
http *http_start(const http_desc *desc, const http_request *req);

// Any thread, any time, including from a callback. Cancels the request if it
// is still running. Once it returns no callback is running and none will
// start.
void http_free(http *h);

// The value of a response header (case-insensitive name), or NULL. Not
// NUL-terminated: *len is its length. Valid during on_response and on_done.
const char *http_header(const http_response *res, const char *name,
                        size_t *len);

/* WebSocket ------------------------------------------------------------- */

typedef struct websocket websocket;

// What to connect to: the opening handshake.
typedef struct {
   const char *url;              // ws:// or wss://
   const char *const *headers;   // "Name: value", NULL-terminated
   const char *const *protocols; // Sec-WebSocket-Protocol, NULL-terminated
} websocket_request;

// How to run the connection; one desc can serve many connections.
typedef struct {
   int connect_timeout_ms;  // 0 = default (10 s)
   int ping_interval_ms;    // 0 = default (30 s), -1 = off
   size_t max_message_size; // 0 = default (16 MiB)
   // websocket_send_* fails while websocket_buffered_amount() would go over
   // this. 0 = no limit.
   size_t max_send_buffer;
   net_tls tls;

   // Run on a network thread. on_close runs exactly once, last, whether the
   // connection opened or not: err is NULL after a clean close handshake (or
   // websocket_close before it opened), and says why otherwise; code is then
   // usually WEBSOCKET_CLOSE_ABNORMAL. A refused upgrade sets err->status.
   // code and reason are the peer's close frame when one arrived (after
   // websocket_close, its answer); websocket_close's own when none did (it
   // never answered, or the connection hadn't opened).
   // All optional.
   //
   // on_open: protocol is the subprotocol the server chose from
   // websocket_request.protocols, "" for none; res is the handshake
   // response (101, headers for http_header), valid during the call.
   void (*on_open)(websocket *w, const char *protocol, const http_response *res,
                   void *user_data);
   void (*on_message)(websocket *w, const char *data, size_t len, bool binary,
                      void *user_data);
   void (*on_close)(websocket *w, int code, const char *reason,
                    const net_error *err, void *user_data);
   // Each pong received: the payload of the websocket_ping it answers
   // (empty for the library's keep-alive pings). Never in the browser.
   void (*on_pong)(websocket *w, const char *data, size_t len,
                   void *user_data);
   void *user_data;
} websocket_desc;

enum {
   WEBSOCKET_CLOSE_NORMAL = 1000,
   WEBSOCKET_CLOSE_GOING_AWAY = 1001,
   WEBSOCKET_CLOSE_PROTOCOL_ERROR = 1002,
   WEBSOCKET_CLOSE_UNSUPPORTED = 1003,
   WEBSOCKET_CLOSE_ABNORMAL = 1006, // never sent: the connection was lost
   WEBSOCKET_CLOSE_INVALID_DATA = 1007,
   WEBSOCKET_CLOSE_TOO_BIG = 1009,
};

//    websocket *w = websocket_start(
//       &(websocket_desc){.on_message = on_message, .on_close = on_close,
//                         .user_data = ctx},
//       &(websocket_request){.url = "wss://example.com/socket"});
//
// Starts connecting on a new network thread and returns at once. desc may be
// NULL for the defaults (and no callbacks); both are copied. NULL only for a
// missing or bad URL or out of memory; everything else is reported through
// the callbacks.
websocket *websocket_start(const websocket_desc *desc,
                           const websocket_request *req);

// Thread-safe. False before on_open, after websocket_close, or when the
// message would take websocket_buffered_amount() over max_send_buffer.
bool websocket_send_text(websocket *w, const char *data, size_t len);
bool websocket_send_binary(websocket *w, const void *data, size_t len);

// Thread-safe. Sends a ping with up to 125 bytes of payload (e.g. a send
// time, for the round trip); on_pong gets it back. False when not open, the
// payload is too long, or in the browser (which has no ping API).
bool websocket_ping(websocket *w, const void *data, size_t len);

// Thread-safe. Bytes queued by websocket_send_* (with frame headers) that
// have not been handed to the OS yet, like the browser's bufferedAmount.
size_t websocket_buffered_amount(websocket *w);

// Thread-safe. Starts the close handshake; on_close follows.
void websocket_close(websocket *w, int code, const char *reason);

// Any thread, any time, including from a callback. Closes the connection if
// it is still open. Once it returns no callback is running and none will
// start.
void websocket_free(websocket *w);

/* Server-Sent Events ---------------------------------------------------- */

// A text/event-stream parser without any I/O. Feed it the body bytes as they
// arrive (e.g. from http's on_data); it calls back once per event. It is not
// the browser's EventSource: http does the request (any method, headers and
// body, as LLM APIs need), and reconnecting is the caller's choice, with
// last_id (send it as Last-Event-ID) and retry_ms below.

typedef struct event_source_parser event_source_parser;

// All NUL-terminated and valid during the call only.
typedef struct {
   const char *type; // the event: field, "message" when there was none
   const char *id;   // the last event ID so far (it carries over), "" if none
   const char *data; // the data: lines joined with "\n"
   size_t len;       // of data
} event_source_event;

typedef void (*event_source_event_fn)(event_source_parser *p,
                                      const event_source_event *ev,
                                      void *user_data);

//    event_source_init(&p, &(event_source_desc){.on_event = on_event,
//                                               .user_data = ctx});
typedef struct {
   event_source_event_fn on_event; // once per event
   void *user_data;
   size_t max; // the largest line or event accepted, 0 = 1 MiB
} event_source_desc;

// Public so it can live on the stack or inside another struct. last_id and
// retry_ms may be read (between feeds, or in on_event); treat the rest as
// private.
struct event_source_parser {
   const char *last_id; // the last id: field, "" if none; for Last-Event-ID
   int retry_ms;        // the last valid retry: field, -1 if none
   char *id_buf;
   size_t id_cap;
   event_source_event_fn on_event;
   void *user_data;
   size_t max; // of one line and of one event's data
   char *line;
   size_t line_len, line_cap;
   char *data;
   size_t data_len, data_cap;
   char event[64];
   bool after_cr; // a following LF ends the same line
};

// desc may be NULL for the defaults (and no callback).
void event_source_init(event_source_parser *p, const event_source_desc *desc);
// Calls on_event for each complete event. False if a line or an event is
// larger than max, or out of memory; the parser must not be fed again then.
bool event_source_feed(event_source_parser *p, const char *in, size_t len);
void event_source_free(event_source_parser *p);

#endif
