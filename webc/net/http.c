/* HTTP client over the core (net_conn.h): one thread per request sends it,
 * reads the head and streams the body to the callbacks.
 *
 * Requests share a small pool: at most NET_MAX_PER_HOST run at once per
 * (host, port, tls), like a browser, and a connection whose response ended
 * cleanly is kept for the next request there (keep-alive) for up to
 * POOL_IDLE_MS.
 *
 * Locks: cb_lock is held while a callback runs (so http_free can wait for
 * it); lock guards conn and the flags; pool.lock guards the pool. Order:
 * cb_lock, pool.lock, lock.
 */

// The browser build uses its own backend (http_emscripten.c).
#ifndef __EMSCRIPTEN__

#include "net.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http_proto.h"
#include "net_conn.h"
#include "net_sys.h"
#include "net_url.h"

#define DEFAULT_CONNECT_TIMEOUT_MS 10000
#define DEFAULT_IDLE_TIMEOUT_MS    120000
#define DEFAULT_MAX_BODY_SIZE      ((size_t)64 << 20)
#define DEFAULT_MAX_REDIRECTS      5
#define READ_SIZE                  16384
#define POOL_IDLE_MS               30000

#ifndef NET_MAX_PER_HOST
#define NET_MAX_PER_HOST 6 // requests at once to one (host, port, tls)
#endif

struct http {
   void (*on_response)(http *h, const http_response *res, void *user_data);
   void (*on_data)(http *h, const char *data, size_t len, void *user_data);
   void (*on_done)(http *h, const http_response *res, const net_error *err,
                   void *user_data);
   void *user_data;
   net_url url;
   char method[16];
   char **headers;
   uint8_t *req_body;
   size_t req_body_len;
   bool has_body;
   int connect_timeout_ms, idle_timeout_ms, timeout_ms;
   int64_t end; // timeout_ms after http_start, -1 for none
   size_t max_body;   // buffered mode (no on_data)
   int max_redirects; // -1: don't follow
   net_tls tls;       // ca_pem is our copy

   // Network thread only.
   char *url_str;      // h->url when the head arrived, for res.url
   char *head;         // a copy of the response head, once it arrived
   http_response res;
   char *body; // buffered mode
   size_t body_len, body_cap;

   net_mutex cb_lock;
   bool freed; // under cb_lock: no more callbacks

   // Network thread only: the pool slot this request holds.
   bool slot, dialed, reused; // reused: conn came from the pool
   char slot_host[256];
   int slot_port;
   bool slot_tls;

   net_mutex lock;
   net_conn *conn; // NULL once the network thread has closed it
   bool aborted, done;
};

static NET_THREAD_LOCAL http *http_current;

/* Callbacks, held under cb_lock */

static void emit_response(http *h) {
   net_mutex_lock(&h->cb_lock);
   if (!h->freed && h->on_response)
      h->on_response(h, &h->res, h->user_data);
   net_mutex_unlock(&h->cb_lock);
}

static void emit_data(http *h, const char *data, size_t len) {
   net_mutex_lock(&h->cb_lock);
   if (!h->freed)
      h->on_data(h, data, len, h->user_data);
   net_mutex_unlock(&h->cb_lock);
}

static void emit_done(http *h, const http_response *res, const net_error *err) {
   net_mutex_lock(&h->cb_lock);
   if (!h->freed && h->on_done)
      h->on_done(h, res, err, h->user_data);
   net_mutex_unlock(&h->cb_lock);
}

static void too_large(http *h, net_error *err) {
   // No %zu: older Windows C runtimes lack it.
   net_error_set(err, NET_ERR_TOO_LARGE, "response body over %llu bytes",
                 (unsigned long long)h->max_body);
}

// Streams body bytes to on_data, or collects them without one. False with
// err set when the buffered body grows past max_body.
static bool deliver(http *h, const char *data, size_t len, net_error *err) {
   if (!len)
      return true;
   if (h->on_data) {
      emit_data(h, data, len);
      return true;
   }
   if (len > h->max_body - h->body_len) {
      too_large(h, err);
      return false;
   }
   if (h->body_len + len + 1 > h->body_cap) {
      size_t cap = h->body_cap ? h->body_cap : 4096;
      while (cap < h->body_len + len + 1)
         cap *= 2;
      char *p = NET_REALLOC(h->body, cap);
      if (!p) {
         net_error_set(err, NET_ERR_NOMEM, "out of memory");
         return false;
      }
      h->body = p;
      h->body_cap = cap;
   }
   memcpy(h->body + h->body_len, data, len);
   h->body_len += len;
   return true;
}

// Copies the head out of the read buffer so the response stays valid until
// on_done, and NUL-terminates the reason phrase in the copy.
static bool keep_head(http *h, const char *buf, size_t used,
                      const http_head *hd, net_error *err) {
   h->head = NET_MALLOC(used + 1);
   if (!h->head) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   memcpy(h->head, buf, used);
   h->head[used] = '\0';
   size_t reason = (size_t)(hd->reason - buf);
   h->head[reason + hd->reason_len] = '\0'; // the CR ending the status line
   h->url_str = net_url_string(&h->url);
   if (!h->url_str) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   h->res = (http_response){
       .url = h->url_str,
       .status = hd->status,
       .version = hd->version,
       .reason = h->head + reason,
       .headers = h->head + (hd->headers - buf),
       .headers_len = hd->headers_len,
   };
   return true;
}

/* The request */

// The earlier of deadline and the total timeout (-1 is "none" for both).
static int64_t capped(http *h, int64_t deadline) {
   if (h->end < 0)
      return deadline;
   return deadline < 0 || h->end < deadline ? h->end : deadline;
}

static int64_t idle_deadline(http *h) {
   return capped(h, h->idle_timeout_ms > 0 ? net_now_ms() + h->idle_timeout_ms
                                           : -1);
}

static bool past_end(http *h) {
   return h->end >= 0 && net_now_ms() >= h->end;
}

static void total_timeout(http *h, net_error *err) {
   net_error_set(err, NET_ERR_TIMEOUT, "request timed out after %d ms",
                 h->timeout_ms);
}

static void conn_error(http *h, const char *doing, net_error *err) {
   const char *e = net_conn_error(h->conn);
   int code = net_conn_code(h->conn);
   if (code == NET_ERR_TIMEOUT && past_end(h))
      total_timeout(h, err);
   else if (strcmp(e, "timed out") == 0)
      net_error_set(err, code, "%s: no answer from the server for %d s", doing,
                    h->idle_timeout_ms / 1000);
   else
      net_error_set(err, code, "%s: %s", doing, e);
}

// Delivers the body bytes in buf. False with err set if the body is
// malformed.
static bool decode(http *h, http_body *b, const char *buf, size_t len,
                   net_error *err) {
   while (len && !b->done) {
      const char *data;
      size_t data_len;
      long used = http_body_decode(b, buf, len, &data, &data_len);
      if (used < 0) {
         net_error_set(err, NET_ERR_PROTOCOL, "malformed chunked body");
         return false;
      }
      if (!deliver(h, data, data_len, err))
         return false;
      buf += used;
      len -= (size_t)used;
   }
   return true;
}

/* The pool */

// Connections are shared only between requests with the same TLS options.
typedef struct {
   char host[256];
   int port;
   bool tls;
   bool skip_verify;
   char *ca_pem; // NULL: the system's roots only
   int active;   // requests holding a slot
   int n_idle;
   net_conn *idle[NET_MAX_PER_HOST];
   int64_t idle_since[NET_MAX_PER_HOST];
} pool_host;

static struct {
   net_slock lock;
   net_scond cond; // a slot came free, or a request was freed
   pool_host *hosts;
   size_t n, cap;
} pool = {NET_SLOCK_INIT, NET_SCOND_INIT, NULL, 0, 0};

static bool same_ca(const char *a, const char *b) {
   return a == b || (a && b && strcmp(a, b) == 0);
}

// pool.lock held. NULL when out of memory (create) or absent.
static pool_host *pool_find(const char *host, int port, bool tls,
                            const net_tls *o, bool create) {
   bool skip = tls && o->insecure_skip_verify;
   const char *ca = tls && !skip ? o->ca_pem : NULL;
   for (size_t i = 0; i < pool.n; i++) {
      pool_host *p = &pool.hosts[i];
      if (p->port == port && p->tls == tls && strcmp(p->host, host) == 0 &&
          p->skip_verify == skip && same_ca(p->ca_pem, ca))
         return p;
   }
   if (!create)
      return NULL;
   char *ca_copy = NULL;
   if (ca) {
      size_t n = strlen(ca) + 1;
      if (!(ca_copy = NET_MALLOC(n)))
         return NULL;
      memcpy(ca_copy, ca, n);
   }
   if (pool.n == pool.cap) {
      size_t cap = pool.cap ? pool.cap * 2 : 8;
      pool_host *hs = NET_REALLOC(pool.hosts, cap * sizeof(*hs));
      if (!hs) {
         NET_FREE(ca_copy);
         return NULL;
      }
      pool.hosts = hs;
      pool.cap = cap;
   }
   pool_host *p = &pool.hosts[pool.n++];
   memset(p, 0, sizeof(*p));
   snprintf(p->host, sizeof(p->host), "%s", host);
   p->port = port;
   p->tls = tls;
   p->skip_verify = skip;
   p->ca_pem = ca_copy;
   return p;
}

// pool.lock held. Moves idle connections past POOL_IDLE_MS into out (up to
// cap; the rest go next time) and drops unused entries. Returns how many.
static size_t pool_expire(net_conn **out, size_t cap) {
   int64_t now = net_now_ms();
   size_t n = 0;
   for (size_t i = 0; i < pool.n;) {
      pool_host *p = &pool.hosts[i];
      for (int k = 0; k < p->n_idle && n < cap;) {
         if (now - p->idle_since[k] < POOL_IDLE_MS) {
            k++;
            continue;
         }
         out[n++] = p->idle[k];
         p->n_idle--;
         p->idle[k] = p->idle[p->n_idle];
         p->idle_since[k] = p->idle_since[p->n_idle];
      }
      if (p->active == 0 && p->n_idle == 0) {
         NET_FREE(p->ca_pem);
         pool.hosts[i] = pool.hosts[--pool.n];
      }
      else
         i++;
   }
   return n;
}

static void free_conns(net_conn **conns, size_t n) {
   for (size_t i = 0; i < n; i++)
      net_conn_free(conns[i]);
}

static bool is_aborted(http *h) {
   net_mutex_lock(&h->lock);
   bool a = h->aborted;
   net_mutex_unlock(&h->lock);
   return a;
}

// Waits for a slot to h->url's host and takes it, with an idle connection
// when the pool has one (*reused). False with err set on timeout or after
// http_free.
static bool pool_acquire(http *h, net_conn **reused, net_error *err) {
   *reused = NULL;
   net_conn *expired[8];
   size_t n_expired;
   bool ok = false;
   net_slock_lock(&pool.lock);
   n_expired = pool_expire(expired, 8);
   for (;;) {
      if (is_aborted(h)) {
         net_error_set(err, NET_ERR_CANCELLED, "cancelled");
         break;
      }
      pool_host *p = pool_find(h->url.host, h->url.port, h->url.secure,
                               &h->tls, true);
      if (!p) {
         net_error_set(err, NET_ERR_NOMEM, "out of memory");
         break;
      }
      if (p->n_idle > 0) {
         *reused = p->idle[--p->n_idle]; // the most recent
         p->active++;
         ok = true;
         break;
      }
      if (p->active < NET_MAX_PER_HOST) {
         p->active++;
         ok = true;
         break;
      }
      if (past_end(h)) {
         total_timeout(h, err);
         break;
      }
      net_scond_wait(&pool.cond, &pool.lock, h->end);
   }
   net_slock_unlock(&pool.lock);
   free_conns(expired, n_expired);
   if (ok) {
      h->slot = true;
      snprintf(h->slot_host, sizeof(h->slot_host), "%s", h->url.host);
      h->slot_port = h->url.port;
      h->slot_tls = h->url.secure;
   }
   return ok;
}

// Gives back h's slot, and keep (may be NULL) as an idle connection.
static void pool_release(http *h, net_conn *keep) {
   if (!h->slot) {
      net_conn_free(keep);
      return;
   }
   h->slot = false;
   net_slock_lock(&pool.lock);
   pool_host *p =
       pool_find(h->slot_host, h->slot_port, h->slot_tls, &h->tls, false);
   if (p) {
      p->active--;
      if (keep && p->n_idle < NET_MAX_PER_HOST) {
         p->idle[p->n_idle] = keep;
         p->idle_since[p->n_idle++] = net_now_ms();
         keep = NULL;
      }
   }
   net_scond_broadcast(&pool.cond);
   net_slock_unlock(&pool.lock);
   net_conn_free(keep);
}

// Wakes requests waiting for a slot, so a freed one notices.
static void pool_wake(void) {
   net_slock_lock(&pool.lock);
   net_scond_broadcast(&pool.cond);
   net_slock_unlock(&pool.lock);
}

// Connects (unless h->conn came from the pool), sends the request on
// h->conn and reads the response head into buf (HTTP_HEAD_MAX): *len bytes,
// the head is the first *used.
static bool exchange(http *h, char *buf, size_t *len, size_t *used,
                     http_head *hd, net_error *err) {
   net_conn *c = h->conn;
   *len = 0;
   int64_t deadline = capped(h, net_now_ms() + h->connect_timeout_ms);
   if (!h->dialed) {
      if (!net_conn_dial(c, h->url.host, h->url.port, h->url.secure, &h->tls,
                         deadline)) {
         if (net_conn_code(c) == NET_ERR_TIMEOUT && past_end(h))
            total_timeout(h, err);
         else
            net_error_set(err, net_conn_code(c), "%s", net_conn_error(c));
         return false;
      }
      h->dialed = true;
   }

   // Room for everything http_build_request writes.
   size_t cap = strlen(h->url.path) + 1024;
   for (size_t i = 0; h->headers && h->headers[i]; i++)
      cap += strlen(h->headers[i]) + 2;
   char *head = NET_MALLOC(cap);
   if (!head) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   int n = http_build_request(head, cap, h->method, &h->url,
                              (const char *const *)h->headers, h->has_body,
                              h->req_body_len);
   if (n < 0) {
      NET_FREE(head);
      net_error_set(err, NET_ERR_PROTOCOL, "invalid request header");
      return false;
   }
   bool sent = net_conn_write_all(c, head, (size_t)n, idle_deadline(h)) &&
               (!h->req_body_len ||
                net_conn_write_all(c, h->req_body, h->req_body_len,
                                   idle_deadline(h)));
   NET_FREE(head);
   if (!sent) {
      conn_error(h, "sending the request", err);
      return false;
   }

   bool head_request = strcmp(h->method, "HEAD") == 0;
   for (;;) {
      int ok = *len ? http_parse_head(buf, *len, head_request, hd, used,
                                      err->message, sizeof(err->message))
                    : 0;
      if (ok < 0) {
         err->code =
             *len >= HTTP_HEAD_MAX ? NET_ERR_TOO_LARGE : NET_ERR_PROTOCOL;
         return false;
      }
      if (ok > 0 && hd->status >= 100 && hd->status < 200) {
         // An interim answer (100 Continue, 103 Early Hints): skip it.
         memmove(buf, buf + *used, *len - *used);
         *len -= *used;
         continue;
      }
      if (ok > 0)
         return true;
      long r = net_conn_read_some(c, buf + *len, HTTP_HEAD_MAX - *len,
                                  idle_deadline(h));
      if (r == NET_CONN_EOF) {
         net_error_set(err, NET_ERR_CLOSED,
                       "connection closed before the response");
         return false;
      }
      if (r < 0) {
         conn_error(h, "waiting for the response", err);
         return false;
      }
      *len += (size_t)r;
   }
}

/* Redirects */

static bool is_redirect(int status) {
   return status == 301 || status == 302 || status == 303 || status == 307 ||
          status == 308;
}

static bool header_named(const char *line, const char *const *names) {
   const char *colon = strchr(line, ':');
   if (!colon)
      return false;
   size_t n = (size_t)(colon - line);
   for (int i = 0; names[i]; i++) {
      if (strlen(names[i]) != n)
         continue;
      size_t k = 0;
      while (k < n &&
             tolower((unsigned char)line[k]) == (unsigned char)names[i][k])
         k++;
      if (k == n)
         return true;
   }
   return false;
}

// Removes the request headers called any of names (lowercase).
static void drop_headers(http *h, const char *const *names) {
   if (!h->headers)
      return;
   size_t out = 0;
   for (size_t i = 0; h->headers[i]; i++) {
      if (header_named(h->headers[i], names))
         NET_FREE(h->headers[i]);
      else
         h->headers[out++] = h->headers[i];
   }
   h->headers[out] = NULL;
}

// Replaces h->conn with pooled (already connected), or with a new one when
// pooled is NULL; the old one is freed. False if http_free came first.
static bool reconnect(http *h, net_conn *pooled, net_error *err) {
   net_conn *fresh = pooled ? pooled : net_conn_new();
   if (!fresh) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   h->dialed = h->reused = pooled != NULL;
   net_mutex_lock(&h->lock);
   net_conn *old = h->conn;
   bool aborted = h->aborted;
   if (!aborted)
      h->conn = fresh;
   net_mutex_unlock(&h->lock);
   if (aborted) {
      net_conn_free(fresh);
      net_error_set(err, NET_ERR_CANCELLED, "cancelled");
      return false;
   }
   net_conn_free(old);
   return true;
}

// Points h at the redirect's target, as fetch does: 303 (and 301 / 302 from
// a POST) become GET without a body, credentials don't go to another
// origin, and https never goes to http.
static bool follow(http *h, const http_head *hd, const char *loc,
                   size_t loc_len, net_error *err) {
   net_url next;
   if (net_url_resolve(&h->url, loc, loc_len, &next) != 0) {
      net_error_set(err, NET_ERR_PROTOCOL, "bad redirect Location: %.*s",
                    (int)(loc_len > 200 ? 200 : loc_len), loc);
      return false;
   }
   if (h->url.secure && !next.secure) {
      net_url_free(&next);
      net_error_set(err, NET_ERR_PROTOCOL,
                    "redirect from https to http refused");
      return false;
   }
   bool to_get =
       (hd->status == 303 && strcmp(h->method, "HEAD") != 0) ||
       ((hd->status == 301 || hd->status == 302) &&
        strcmp(h->method, "POST") == 0);
   if (to_get) {
      static const char *const body_headers[] = {
          "content-type", "content-encoding", "content-language",
          "content-location", NULL};
      snprintf(h->method, sizeof(h->method), "GET");
      NET_FREE(h->req_body);
      h->req_body = NULL;
      h->req_body_len = 0;
      h->has_body = false;
      drop_headers(h, body_headers);
   }
   if (!net_url_same_origin(&h->url, &next)) {
      // Credentials, and a Host the caller set for the old origin.
      static const char *const origin_bound[] = {
          "authorization", "cookie", "proxy-authorization", "host", NULL};
      drop_headers(h, origin_bound);
   }
   net_url_free(&h->url);
   h->url = next;
   return reconnect(h, NULL, err);
}

/* The request */

// A pooled connection still open: nothing to read and not closed.
static bool ascii_eq_n(const char *a, const char *b, size_t n) {
   for (size_t i = 0; i < n; i++) {
      if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
         return false;
   }
   return true;
}

static bool conn_alive(net_conn *c) {
   char b;
   return net_conn_read(c, &b, 1) == NET_CONN_AGAIN;
}

static bool idempotent(const char *method) {
   static const char *const ok[] = {"GET",    "HEAD",  "OPTIONS",
                                    "PUT",    "DELETE", "TRACE", NULL};
   for (int i = 0; ok[i]; i++) {
      if (strcmp(method, ok[i]) == 0)
         return true;
   }
   return false;
}

// The response's Connection header has "close".
static bool says_close(const http_head *hd) {
   size_t len;
   const char *v = http_header_find(hd->headers, hd->headers_len, "connection",
                                    &len);
   for (size_t i = 0; v && i + 5 <= len; i++) {
      if (ascii_eq_n(v + i, "close", 5))
         return true;
   }
   return false;
}

static void request(http *h, net_error *err) {
   char *buf = NET_MALLOC(HTTP_HEAD_MAX);
   if (!buf) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return;
   }
   size_t len = 0, used = 0;
   http_head hd;
   bool keep = false;
   for (int redirects = 0;; redirects++) {
      net_conn *pooled;
      if (!pool_acquire(h, &pooled, err))
         goto out;
      if (pooled && !reconnect(h, pooled, err))
         goto out;
      // The server may have closed an idle connection: check before use.
      if (h->reused && !conn_alive(h->conn) && !reconnect(h, NULL, err))
         goto out;
      if (!exchange(h, buf, &len, &used, &hd, err)) {
         // A reused connection that failed before any answer was probably
         // closed under us; send an idempotent request again, once.
         bool retry = h->reused && len == 0 && err->code == NET_ERR_CLOSED &&
                      idempotent(h->method);
         if (!retry || !reconnect(h, NULL, err))
            goto out;
         *err = (net_error){0};
         if (!exchange(h, buf, &len, &used, &hd, err))
            goto out;
      }
      size_t loc_len = 0;
      const char *loc =
          is_redirect(hd.status) && h->max_redirects >= 0
              ? http_header_find(hd.headers, hd.headers_len, "location",
                                 &loc_len)
              : NULL;
      if (!loc)
         break; // the final answer
      if (redirects == h->max_redirects) {
         net_error_set(err, NET_ERR_PROTOCOL, "too many redirects (%d)",
                       h->max_redirects);
         goto out;
      }
      pool_release(h, NULL); // this connection's body isn't read: not kept
      if (!follow(h, &hd, loc, loc_len, err))
         goto out;
   }

   net_conn *c = h->conn;
   if (!keep_head(h, buf, used, &hd, err))
      goto out;
   emit_response(h);
   if (!h->on_data && hd.body == HTTP_BODY_LENGTH && hd.length > h->max_body) {
      too_large(h, err);
      goto out;
   }
   http_body b;
   http_body_init(&b, &hd);
   if (!decode(h, &b, buf + used, len - used, err))
      goto out;
   while (!b.done) {
      long r = net_conn_read_some(c, buf, READ_SIZE, idle_deadline(h));
      if (r == NET_CONN_EOF) {
         if (b.kind != HTTP_BODY_CLOSE)
            net_error_set(err, NET_ERR_CLOSED,
                          "connection closed before the end of the body");
         break;
      }
      if (r < 0) {
         conn_error(h, "reading the response", err);
         break;
      }
      if (!decode(h, &b, buf, (size_t)r, err))
         break;
   }
   keep = b.done && !err->code && b.kind != HTTP_BODY_CLOSE &&
          hd.version == 11 && !says_close(&hd);
out:
   NET_FREE(buf);
   net_conn *kept = NULL;
   if (keep) {
      net_mutex_lock(&h->lock);
      if (!h->aborted) { // a cancelled connection can't be reused
         kept = h->conn;
         h->conn = NULL;
      }
      net_mutex_unlock(&h->lock);
   }
   pool_release(h, kept);
}

/* Lifetime */

static void http_destroy(http *h) {
   net_url_free(&h->url);
   NET_FREE(h->url_str);
   NET_FREE((char *)h->tls.ca_pem);
   net_strv_free(h->headers);
   NET_FREE(h->req_body);
   NET_FREE(h->head);
   NET_FREE(h->body);
   net_conn_free(h->conn);
   net_mutex_destroy(&h->lock);
   net_mutex_destroy(&h->cb_lock);
   NET_FREE(h);
}

static void http_run(void *arg) {
   http *h = arg;
   http_current = h;
   net_error err = {0};
   request(h, &err);

   net_mutex_lock(&h->lock);
   net_conn *conn = h->conn;
   h->conn = NULL;
   net_mutex_unlock(&h->lock);
   net_conn_free(conn);

   if (h->head && !h->on_data && !err.code) {
      h->res.body = h->body ? h->body : "";
      h->res.body_len = h->body_len;
      if (h->body)
         h->body[h->body_len] = '\0';
   }
   emit_done(h, h->head ? &h->res : NULL, err.code ? &err : NULL);

   net_mutex_lock(&h->lock);
   h->done = true;
   bool free_now = h->aborted;
   net_mutex_unlock(&h->lock);
   if (free_now)
      http_destroy(h);
}

http *http_start(const http_desc *desc, const http_request *req) {
   if (!req)
      return NULL;
   http_desc o = desc ? *desc : (http_desc){0};
   http_request r = *req;
   http *h = NET_CALLOC(1, sizeof(*h));
   if (!h)
      return NULL;
   const char *method = r.method ? r.method : r.body ? "POST" : "GET";
   size_t method_len = strlen(method);
   if (!r.url || net_url_parse(r.url, &h->url) != 0) {
      NET_FREE(h);
      return NULL;
   }
   if (h->url.scheme != NET_HTTP || method_len == 0 ||
       method_len >= sizeof(h->method)) {
      net_url_free(&h->url);
      NET_FREE(h);
      return NULL;
   }
   for (size_t i = 0; i <= method_len; i++)
      h->method[i] = (char)toupper((unsigned char)method[i]);
   h->on_response = o.on_response;
   h->on_data = o.on_data;
   h->on_done = o.on_done;
   h->user_data = o.user_data;
   h->timeout_ms = o.timeout_ms > 0 ? o.timeout_ms : 0;
   h->end = h->timeout_ms ? net_now_ms() + h->timeout_ms : -1;
   h->connect_timeout_ms = o.connect_timeout_ms > 0
                               ? o.connect_timeout_ms
                               : DEFAULT_CONNECT_TIMEOUT_MS;
   h->max_body = o.max_body_size ? o.max_body_size : DEFAULT_MAX_BODY_SIZE;
   h->max_redirects = o.max_redirects == 0  ? DEFAULT_MAX_REDIRECTS
                      : o.max_redirects < 0 ? -1
                                            : o.max_redirects;
   h->idle_timeout_ms = o.idle_timeout_ms == 0  ? DEFAULT_IDLE_TIMEOUT_MS
                        : o.idle_timeout_ms < 0 ? 0
                                                : o.idle_timeout_ms;
   net_mutex_init(&h->lock);
   net_mutex_init(&h->cb_lock);

   bool ok = true;
   h->tls.insecure_skip_verify = o.tls.insecure_skip_verify;
   if (o.tls.ca_pem) {
      size_t n = strlen(o.tls.ca_pem) + 1;
      char *ca = NET_MALLOC(n);
      if (ca)
         memcpy(ca, o.tls.ca_pem, n);
      h->tls.ca_pem = ca;
      ok = ca != NULL;
   }
   h->headers = net_strv_copy(r.headers, &ok);
   if (ok && r.body) {
      h->has_body = true;
      h->req_body_len = r.body_len;
      h->req_body = NET_MALLOC(r.body_len ? r.body_len : 1);
      if (h->req_body)
         memcpy(h->req_body, r.body, r.body_len);
      else
         ok = false;
   }
   h->conn = ok ? net_conn_new() : NULL;
   if (!h->conn || !net_thread_start(http_run, h)) {
      http_destroy(h);
      return NULL;
   }
   return h;
}

void http_free(http *h) {
   if (!h)
      return;
   bool self = http_current == h;
   if (!self)
      net_mutex_lock(&h->cb_lock);
   h->freed = true;
   if (!self)
      net_mutex_unlock(&h->cb_lock);

   net_mutex_lock(&h->lock);
   h->aborted = true;
   bool free_now = h->done;
   if (!free_now && h->conn)
      net_conn_cancel(h->conn);
   net_mutex_unlock(&h->lock);
   if (free_now)
      http_destroy(h);
   else
      pool_wake(); // in case it is waiting for a slot
}

#endif
