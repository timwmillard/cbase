/* HTTP client over the core (net_conn.h): one thread per request sends it,
 * reads the head and streams the body to the callbacks.
 *
 * Locks: cb_lock is held while a callback runs (so http_free can wait for
 * it); lock guards conn and the flags. Order: cb_lock, lock.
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

   // Network thread only.
   char *url_str;      // h->url when the head arrived, for res.url
   char *head;         // a copy of the response head, once it arrived
   http_response res;
   char *body; // buffered mode
   size_t body_len, body_cap;

   net_mutex cb_lock;
   bool freed; // under cb_lock: no more callbacks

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
      char *p = realloc(h->body, cap);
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
   h->head = malloc(used + 1);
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

// Connects, sends the request on h->conn and reads the response head into
// buf (HTTP_HEAD_MAX): *len bytes, the head is the first *used.
static bool exchange(http *h, char *buf, size_t *len, size_t *used,
                     http_head *hd, net_error *err) {
   net_conn *c = h->conn;
   int64_t deadline = capped(h, net_now_ms() + h->connect_timeout_ms);
   if (!net_conn_dial(c, h->url.host, h->url.port, h->url.secure, deadline)) {
      if (net_conn_code(c) == NET_ERR_TIMEOUT && past_end(h))
         total_timeout(h, err);
      else
         net_error_set(err, net_conn_code(c), "%s", net_conn_error(c));
      return false;
   }

   // Room for everything http_build_request writes.
   size_t cap = strlen(h->url.path) + 1024;
   for (size_t i = 0; h->headers && h->headers[i]; i++)
      cap += strlen(h->headers[i]) + 2;
   char *head = malloc(cap);
   if (!head) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
   int n = http_build_request(head, cap, h->method, &h->url,
                              (const char *const *)h->headers, h->has_body,
                              h->req_body_len);
   if (n < 0) {
      free(head);
      net_error_set(err, NET_ERR_PROTOCOL, "invalid request header");
      return false;
   }
   bool sent = net_conn_write_all(c, head, (size_t)n, idle_deadline(h)) &&
               (!h->req_body_len ||
                net_conn_write_all(c, h->req_body, h->req_body_len,
                                   idle_deadline(h)));
   free(head);
   if (!sent) {
      conn_error(h, "sending the request", err);
      return false;
   }

   bool head_request = strcmp(h->method, "HEAD") == 0;
   *len = 0;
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
         free(h->headers[i]);
      else
         h->headers[out++] = h->headers[i];
   }
   h->headers[out] = NULL;
}

// A new connection for the next request; the old one is freed. False if
// http_free came first.
static bool reconnect(http *h, net_error *err) {
   net_conn *fresh = net_conn_new();
   if (!fresh) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return false;
   }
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
      free(h->req_body);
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
   return reconnect(h, err);
}

/* The request */

static void request(http *h, net_error *err) {
   char *buf = malloc(HTTP_HEAD_MAX);
   if (!buf) {
      net_error_set(err, NET_ERR_NOMEM, "out of memory");
      return;
   }
   size_t len = 0, used = 0;
   http_head hd;
   for (int redirects = 0;; redirects++) {
      if (!exchange(h, buf, &len, &used, &hd, err))
         goto out;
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
out:
   free(buf);
}

/* Lifetime */

static void http_destroy(http *h) {
   net_url_free(&h->url);
   free(h->url_str);
   net_strv_free(h->headers);
   free(h->req_body);
   free(h->head);
   free(h->body);
   net_conn_free(h->conn);
   net_mutex_destroy(&h->lock);
   net_mutex_destroy(&h->cb_lock);
   free(h);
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
   http *h = calloc(1, sizeof(*h));
   if (!h)
      return NULL;
   const char *method = r.method ? r.method : r.body ? "POST" : "GET";
   size_t method_len = strlen(method);
   if (!r.url || net_url_parse(r.url, &h->url) != 0) {
      free(h);
      return NULL;
   }
   if (h->url.scheme != NET_HTTP || method_len == 0 ||
       method_len >= sizeof(h->method)) {
      net_url_free(&h->url);
      free(h);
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
   h->headers = net_strv_copy(r.headers, &ok);
   if (ok && r.body) {
      h->has_body = true;
      h->req_body_len = r.body_len;
      h->req_body = malloc(r.body_len ? r.body_len : 1);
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
}

#endif
