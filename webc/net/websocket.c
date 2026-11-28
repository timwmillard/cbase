/* WebSocket client over the core (net_conn.h): one thread per connection
 * runs the handshake and then the frame loop from websocket_proto.c.
 *
 * Locks: cb_lock is held while a callback runs (so websocket_free can wait for
 * it); lock guards the outgoing queue, the flags and conn. Order: cb_lock,
 * lock.
 */

// The browser build uses its own backend (websocket_emscripten.c).
#ifndef __EMSCRIPTEN__

#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_conn.h"
#include "net_sys.h"
#include "net_url.h"
#include "websocket_proto.h"

#define DEFAULT_CONNECT_TIMEOUT_MS 10000
#define DEFAULT_PING_INTERVAL_MS   30000
#define DEFAULT_MAX_MESSAGE        (16u << 20)
#define CLOSE_TIMEOUT_MS           5000

struct websocket {
   void (*on_open)(websocket *w, const char *protocol, const http_response *res,
                   void *user_data);
   void (*on_message)(websocket *w, const char *data, size_t len, bool binary,
                      void *user_data);
   void (*on_close)(websocket *w, int code, const char *reason,
                    const net_error *err, void *user_data);
   void (*on_pong)(websocket *w, const char *data, size_t len,
                   void *user_data);
   void *user_data;
   net_url url;
   char **headers, **protocols;
   int connect_timeout_ms, ping_interval_ms;
   size_t max_send; // 0: no limit
   net_tls tls;     // ca_pem is our copy

   net_mutex cb_lock;
   bool freed; // under cb_lock: no more callbacks

   net_mutex lock;
   net_conn *conn; // NULL once the network thread has closed it
   uint8_t *out;   // encoded frames waiting for the network thread
   size_t out_len, out_cap;
   size_t buffered; // queued bytes not yet written: out and the batch
   bool open, closing, aborted, done;
   int close_code;
   char close_reason[124];
   uint64_t rng;

   // Network thread only.
   websocket_reader reader;
   char protocol[128];  // negotiated
   char *answer;        // the handshake response, until on_open
   http_response res;
   char *url_str;
};

static NET_THREAD_LOCAL websocket *websocket_current;

// Not for cryptography: masks only need to be unpredictable to
// intermediaries. Seeded from net_random.
static uint64_t next_random(uint64_t *s) {
   *s ^= *s >> 12;
   *s ^= *s << 25;
   *s ^= *s >> 27;
   return *s * 2685821657736338717ull;
}

static void random_mask(websocket *w, uint8_t mask[4]) {
   uint64_t r = next_random(&w->rng);
   for (int k = 0; k < 4; k++)
      mask[k] = (uint8_t)(r >> (k * 8 + 32));
}

// Caller holds lock.
static void wake(websocket *w) {
   if (w->conn)
      net_conn_wake(w->conn);
}

/* Callbacks, held under cb_lock */

static void emit_open(websocket *w) {
   net_mutex_lock(&w->cb_lock);
   if (!w->freed && w->on_open)
      w->on_open(w, w->protocol, &w->res, w->user_data);
   net_mutex_unlock(&w->cb_lock);
}

static void emit_message(websocket *w, const uint8_t *data, size_t len,
                         bool binary) {
   net_mutex_lock(&w->cb_lock);
   if (!w->freed && w->on_message)
      w->on_message(w, len ? (const char *)data : "", len, binary,
                    w->user_data);
   net_mutex_unlock(&w->cb_lock);
}

static void emit_pong(websocket *w, const uint8_t *data, size_t len) {
   net_mutex_lock(&w->cb_lock);
   if (!w->freed && w->on_pong)
      w->on_pong(w, len ? (const char *)data : "", len, w->user_data);
   net_mutex_unlock(&w->cb_lock);
}

static void emit_close(websocket *w, int code, const char *reason,
                       const net_error *err) {
   net_mutex_lock(&w->cb_lock);
   if (!w->freed && w->on_close)
      w->on_close(w, code, reason, err, w->user_data);
   net_mutex_unlock(&w->cb_lock);
}

/* Outgoing frames */

// Caller holds lock.
static bool queue_frame(websocket *w, int op, const void *data, size_t len) {
   size_t need = w->out_len + len + WEBSOCKET_FRAME_HEADER_MAX;
   if (need > w->out_cap) {
      size_t cap = w->out_cap ? w->out_cap : 4096;
      while (cap < need)
         cap *= 2;
      uint8_t *p = NET_REALLOC(w->out, cap);
      if (!p)
         return false;
      w->out = p;
      w->out_cap = cap;
   }
   uint8_t mask[4];
   random_mask(w, mask);
   size_t n = websocket_frame_encode(w->out + w->out_len, op, data, len, mask);
   w->out_len += n;
   w->buffered += n;
   return true;
}

static void queue_control(websocket *w, int op, const void *data, size_t len) {
   net_mutex_lock(&w->lock);
   queue_frame(w, op, data, len);
   net_mutex_unlock(&w->lock);
}

/* The handshake */

static void ws_conn_error(websocket *w, const char *doing, net_error *err) {
   net_error_set(err, net_conn_code(w->conn), "%s%s%s", doing,
                 doing[0] ? ": " : "", net_conn_error(w->conn));
}

// Keeps the handshake response for on_open, with the reason phrase
// NUL-terminated in the copy.
static bool keep_answer(websocket *w, const char *resp,
                        const websocket_answer *an) {
   w->answer = NET_MALLOC(an->consumed + 1);
   if (!w->answer)
      return false;
   memcpy(w->answer, resp, an->consumed);
   w->answer[an->consumed] = '\0';
   size_t reason = (size_t)(an->reason - resp);
   w->answer[reason + an->reason_len] = '\0';
   snprintf(w->protocol, sizeof(w->protocol), "%.*s", (int)an->protocol_len,
            an->protocol ? an->protocol : "");
   w->url_str = net_url_string(&w->url);
   if (!w->url_str)
      return false;
   w->res = (http_response){
       .url = w->url_str,
       .status = an->status,
       .version = resp[7] == '0' ? 10 : 11,
       .reason = w->answer + reason,
       .headers = w->answer + (an->headers - resp),
       .headers_len = an->headers_len,
   };
   return true;
}

static bool handshake(websocket *w, int64_t deadline, net_error *err) {
   uint8_t nonce[16];
   char key[25];
   net_random(nonce, sizeof(nonce));
   websocket_make_key(nonce, key);

   // Room for everything websocket_build_request writes.
   size_t cap = strlen(w->url.path) + 1024;
   for (size_t i = 0; w->headers && w->headers[i]; i++)
      cap += strlen(w->headers[i]) + 2;
   for (size_t i = 0; w->protocols && w->protocols[i]; i++)
      cap += strlen(w->protocols[i]) + 2;
   char *req = NET_MALLOC(cap);
   if (!req) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   int n = websocket_build_request(req, cap, &w->url, key,
                                   (const char *const *)w->headers,
                                   (const char *const *)w->protocols);
   if (n < 0) {
      NET_FREE(req);
      net_error_set(err, NET_ERR_PROTOCOL, "invalid request header");
      return false;
   }
   bool sent = net_conn_write_all(w->conn, req, (size_t)n, deadline);
   NET_FREE(req);
   if (!sent) {
      ws_conn_error(w, "handshake", err);
      return false;
   }

   char resp[16400];
   size_t len = 0;
   for (;;) {
      long r =
          net_conn_read_some(w->conn, resp + len, sizeof(resp) - len, deadline);
      if (r == NET_CONN_EOF) {
         net_error_set(err, NET_ERR_CLOSED,
                       "connection closed during the handshake");
         return false;
      }
      if (r < 0) {
         ws_conn_error(w, "handshake", err);
         return false;
      }
      len += (size_t)r;
      websocket_answer an;
      int ok = websocket_parse_response(resp, len, key,
                                        (const char *const *)w->protocols, &an,
                                        err->message, sizeof(err->message));
      if (ok < 0) {
         err->code = len > 16384 ? NET_ERR_TOO_LARGE : NET_ERR_PROTOCOL;
         err->status = an.status == 101 ? 0 : an.status;
         return false;
      }
      size_t used = an.consumed;
      if (ok > 0) {
         if (!keep_answer(w, resp, &an)) {
            net_error_set(err, NET_ERR_NOMEM, "out of memory");
            return false;
         }
         // Frames the server sent right after its answer.
         if (len > used &&
             !websocket_reader_feed(&w->reader, resp + used, len - used)) {
            net_error_set(err, NET_ERR_NOMEM, "out of memory");
            return false;
         }
         return true;
      }
   }
}

/* The open connection */

typedef struct {
   uint8_t *buf;
   size_t len, pos, cap;
} out_buf;

// Takes the frames queued by other threads. Returns whether the user has
// asked to close (the close frame is then in the batch).
static bool take_queue(websocket *w, out_buf *o, bool *aborted) {
   net_mutex_lock(&w->lock);
   if (o->pos == o->len) {
      uint8_t *buf = o->buf;
      size_t cap = o->cap;
      o->buf = w->out;
      o->cap = w->out_cap;
      o->len = w->out_len;
      o->pos = 0;
      w->out = buf;
      w->out_cap = cap;
      w->out_len = 0;
   }
   bool closing = w->closing && w->out_len == 0;
   *aborted = w->aborted;
   net_mutex_unlock(&w->lock);
   return closing;
}

static void run_open(websocket *w, int *code, char *reason, net_error *err) {
   out_buf o = {0};
   int64_t now = net_now_ms();
   int64_t ping_every = w->ping_interval_ms;
   int64_t next_ping = now + ping_every, last_recv = now;
   int64_t close_deadline = 0;
   bool sent_close = false, got_close = false;

   for (;;) {
      bool aborted;
      bool user_closing = take_queue(w, &o, &aborted);
      if (aborted)
         break;
      if (user_closing && !sent_close) {
         sent_close = true;
         close_deadline = net_now_ms() + CLOSE_TIMEOUT_MS;
         net_mutex_lock(&w->lock);
         *code = w->close_code;
         snprintf(reason, 124, "%s", w->close_reason);
         net_mutex_unlock(&w->lock);
      }

      while (o.pos < o.len) {
         long n = net_conn_write(w->conn, o.buf + o.pos, o.len - o.pos);
         if (n == NET_CONN_ERR) {
            ws_conn_error(w, "", err);
            goto out;
         }
         if (n == NET_CONN_AGAIN)
            break;
         o.pos += (size_t)n;
         net_mutex_lock(&w->lock);
         w->buffered -= (size_t)n;
         net_mutex_unlock(&w->lock);
      }
      if (got_close && o.pos == o.len) {
         *err = (net_error){0};
         break; // close handshake complete
      }
      if (o.pos == o.len) {
         // Frames queued while this batch was going out: their wake-up may
         // already have been used, so don't wait for another.
         net_mutex_lock(&w->lock);
         bool more = w->out_len > 0;
         net_mutex_unlock(&w->lock);
         if (more)
            continue;
      }

      int64_t deadline = ping_every > 0 ? next_ping : -1;
      if (sent_close && (deadline < 0 || close_deadline < deadline))
         deadline = close_deadline;
      int events = NET_READ | (o.pos < o.len ? NET_WRITE : 0);
      if (net_conn_wait(w->conn, events, deadline) == NET_CONN_ERR) {
         ws_conn_error(w, "", err);
         break;
      }

      // Read whatever is there.
      for (;;) {
         uint8_t buf[16384];
         long n = net_conn_read(w->conn, buf, sizeof(buf));
         if (n == NET_CONN_AGAIN)
            break;
         if (n < 0) {
            if (sent_close)
               *err = (net_error){0}; // the server closed after our close
            else if (n == NET_CONN_EOF)
               net_error_set(err, NET_ERR_CLOSED, "connection closed by server");
            else
               ws_conn_error(w, "", err);
            goto out;
         }
         last_recv = net_now_ms();
         if (!websocket_reader_feed(&w->reader, buf, (size_t)n)) {
            net_error_set(err, NET_ERR_NOMEM, "out of memory");
            goto out;
         }
         for (;;) {
            websocket_event ev = websocket_reader_next(&w->reader);
            if (ev.type == WEBSOCKET_EV_NONE)
               break;
            switch (ev.type) {
            case WEBSOCKET_EV_TEXT:
            case WEBSOCKET_EV_BINARY:
               if (!sent_close)
                  emit_message(w, ev.data, ev.len,
                               ev.type == WEBSOCKET_EV_BINARY);
               break;
            case WEBSOCKET_EV_PING:
               queue_control(w, WEBSOCKET_OP_PONG, ev.data, ev.len);
               break;
            case WEBSOCKET_EV_PONG:
               if (!sent_close)
                  emit_pong(w, ev.data, ev.len);
               break;
            case WEBSOCKET_EV_CLOSE:
               got_close = true;
               *code = ev.code;
               snprintf(reason, 124, "%s", ev.reason);
               if (!sent_close) {
                  uint8_t payload[125];
                  size_t len =
                      ev.code == 1005
                          ? 0
                          : websocket_close_payload(payload, ev.code, NULL);
                  queue_control(w, WEBSOCKET_OP_CLOSE, payload, len);
                  sent_close = true;
                  net_mutex_lock(&w->lock);
                  w->closing = true;
                  net_mutex_unlock(&w->lock);
               }
               break;
            case WEBSOCKET_EV_ERROR: {
               uint8_t payload[125];
               size_t len =
                   websocket_close_payload(payload, ev.code, ev.reason);
               queue_control(w, WEBSOCKET_OP_CLOSE, payload, len);
               *code = ev.code;
               net_error_set(err,
                             ev.code == WEBSOCKET_CLOSE_TOO_BIG
                                 ? NET_ERR_TOO_LARGE
                                 : NET_ERR_PROTOCOL,
                             "protocol error: %s", ev.reason);
               // Best effort: flush the close frame, then drop the line.
               take_queue(w, &o, &aborted);
               while (o.pos < o.len) {
                  long m =
                      net_conn_write(w->conn, o.buf + o.pos, o.len - o.pos);
                  if (m <= 0)
                     break;
                  o.pos += (size_t)m;
               }
               goto out;
            }
            case WEBSOCKET_EV_NONE:
               break;
            }
            if (got_close)
               break;
         }
         if (got_close)
            break;
      }

      now = net_now_ms();
      if (sent_close && now >= close_deadline && !got_close)
         break; // the server never answered our close
      if (ping_every > 0 && now >= next_ping && !sent_close) {
         if (now - last_recv > 2 * ping_every) {
            net_error_set(err, NET_ERR_TIMEOUT,
                          "connection timed out (no pong)");
            *code = WEBSOCKET_CLOSE_ABNORMAL;
            break;
         }
         queue_control(w, WEBSOCKET_OP_PING, NULL, 0);
         next_ping = now + ping_every;
      }
   }
out:
   NET_FREE(o.buf);
}

/* Lifetime */

static void websocket_destroy(websocket *w) {
   net_url_free(&w->url);
   NET_FREE(w->url_str);
   NET_FREE((char *)w->tls.ca_pem);
   net_strv_free(w->headers);
   net_strv_free(w->protocols);
   NET_FREE(w->out);
   NET_FREE(w->answer);
   websocket_reader_free(&w->reader);
   net_conn_free(w->conn);
   net_mutex_destroy(&w->lock);
   net_mutex_destroy(&w->cb_lock);
   NET_FREE(w);
}

static void websocket_run(void *arg) {
   websocket *w = arg;
   websocket_current = w;
   net_error err = {0};
   char reason[124] = "";
   int code = WEBSOCKET_CLOSE_ABNORMAL;
   int64_t deadline = net_now_ms() + w->connect_timeout_ms;
   if (!net_conn_dial(w->conn, w->url.host, w->url.port, w->url.secure, &w->tls,
                      deadline)) {
      ws_conn_error(w, "", &err);
   } else if (handshake(w, deadline, &err)) {
      net_mutex_lock(&w->lock);
      bool go = !w->closing && !w->aborted;
      w->open = go;
      net_mutex_unlock(&w->lock);
      if (go) {
         emit_open(w);
         NET_FREE(w->answer);
         w->answer = NULL;
         run_open(w, &code, reason, &err);
      }
   }

   net_mutex_lock(&w->lock);
   w->open = false;
   w->closing = true;
   net_conn *conn = w->conn;
   w->conn = NULL;
   bool cancelled = err.code == NET_ERR_CANCELLED;
   if (code == WEBSOCKET_CLOSE_ABNORMAL && w->close_code &&
       (!err.code || cancelled)) {
      code = w->close_code; // closed before it opened, or close timed out
      snprintf(reason, sizeof(reason), "%s", w->close_reason);
   }
   net_mutex_unlock(&w->lock);
   net_conn_free(conn);

   emit_close(w, code, reason, err.code && !cancelled ? &err : NULL);

   net_mutex_lock(&w->lock);
   w->done = true;
   bool free_now = w->aborted;
   net_mutex_unlock(&w->lock);
   if (free_now)
      websocket_destroy(w);
}

websocket *websocket_start(const websocket_desc *desc,
                           const websocket_request *req) {
   if (!req)
      return NULL;
   websocket_desc o = desc ? *desc : (websocket_desc){0};
   websocket_request r = *req;
   websocket *w = NET_CALLOC(1, sizeof(*w));
   if (!w)
      return NULL;
   if (!r.url || net_url_parse(r.url, &w->url) != 0) {
      NET_FREE(w);
      return NULL;
   }
   if (w->url.scheme != NET_WS) {
      net_url_free(&w->url);
      NET_FREE(w);
      return NULL;
   }
   w->on_open = o.on_open;
   w->on_message = o.on_message;
   w->on_pong = o.on_pong;
   w->on_close = o.on_close;
   w->user_data = o.user_data;
   w->max_send = o.max_send_buffer;
   w->connect_timeout_ms = o.connect_timeout_ms > 0
                               ? o.connect_timeout_ms
                               : DEFAULT_CONNECT_TIMEOUT_MS;
   w->ping_interval_ms = o.ping_interval_ms == 0  ? DEFAULT_PING_INTERVAL_MS
                         : o.ping_interval_ms < 0 ? 0
                                                  : o.ping_interval_ms;
   websocket_reader_init(&w->reader, false,
                         o.max_message_size ? o.max_message_size
                                            : DEFAULT_MAX_MESSAGE);
   net_random(&w->rng, sizeof(w->rng));
   w->rng |= 1; // xorshift must not start at zero
   net_mutex_init(&w->lock);
   net_mutex_init(&w->cb_lock);

   bool ok = true;
   w->tls.insecure_skip_verify = o.tls.insecure_skip_verify;
   if (o.tls.ca_pem) {
      size_t n = strlen(o.tls.ca_pem) + 1;
      char *ca = NET_MALLOC(n);
      if (ca)
         memcpy(ca, o.tls.ca_pem, n);
      w->tls.ca_pem = ca;
      ok = ca != NULL;
   }
   w->headers = net_strv_copy(r.headers, &ok);
   w->protocols = net_strv_copy(r.protocols, &ok);
   w->conn = ok ? net_conn_new() : NULL;
   if (!w->conn || !net_thread_start(websocket_run, w)) {
      websocket_destroy(w);
      return NULL;
   }
   return w;
}

static bool send_message(websocket *w, int op, const void *data, size_t len) {
   net_mutex_lock(&w->lock);
   bool room = !w->max_send || (len <= w->max_send &&
                                w->buffered <= w->max_send - len);
   bool ok = w->open && !w->closing && room && queue_frame(w, op, data, len);
   if (ok)
      wake(w);
   net_mutex_unlock(&w->lock);
   return ok;
}

bool websocket_ping(websocket *w, const void *data, size_t len) {
   if (len > 125)
      return false; // a control frame's limit
   net_mutex_lock(&w->lock);
   bool ok = w->open && !w->closing &&
             queue_frame(w, WEBSOCKET_OP_PING, data, len);
   if (ok)
      wake(w);
   net_mutex_unlock(&w->lock);
   return ok;
}

size_t websocket_buffered_amount(websocket *w) {
   net_mutex_lock(&w->lock);
   size_t n = w->buffered;
   net_mutex_unlock(&w->lock);
   return n;
}

bool websocket_send_text(websocket *w, const char *data, size_t len) {
   return send_message(w, WEBSOCKET_OP_TEXT, data, len);
}

bool websocket_send_binary(websocket *w, const void *data, size_t len) {
   return send_message(w, WEBSOCKET_OP_BINARY, data, len);
}

void websocket_close(websocket *w, int code, const char *reason) {
   net_mutex_lock(&w->lock);
   if (!w->closing) {
      w->closing = true;
      w->close_code = code;
      snprintf(w->close_reason, sizeof(w->close_reason), "%s",
               reason ? reason : "");
      if (w->open) {
         uint8_t payload[125];
         size_t n = websocket_close_payload(payload, code, reason);
         queue_frame(w, WEBSOCKET_OP_CLOSE, payload, n);
         wake(w);
      } else if (w->conn) {
         net_conn_cancel(w->conn); // still connecting: give up
      }
   }
   net_mutex_unlock(&w->lock);
}

void websocket_free(websocket *w) {
   if (!w)
      return;
   bool self = websocket_current == w;
   if (!self)
      net_mutex_lock(&w->cb_lock);
   w->freed = true;
   if (!self)
      net_mutex_unlock(&w->cb_lock);

   net_mutex_lock(&w->lock);
   w->aborted = true;
   bool free_now = w->done;
   if (!free_now && w->conn)
      net_conn_cancel(w->conn);
   net_mutex_unlock(&w->lock);
   if (free_now)
      websocket_destroy(w);
}

#endif
