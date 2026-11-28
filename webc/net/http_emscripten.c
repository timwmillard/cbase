/* HTTP client for the browser (Emscripten): http_* from net.h on the
 * browser's fetch, through a small EM_JS shim. A ReadableStream reader
 * streams the body to on_data as it arrives (SSE, LLM token streams), or it
 * is collected for on_done without one, as on native. http_free aborts the
 * fetch with an AbortController. Replaces http.c under __EMSCRIPTEN__.
 *
 * Callbacks run on the browser's main thread. The browser owns the
 * connection: timeout_ms is honoured (setTimeout, then abort), but
 * connect_timeout_ms and idle_timeout_ms are ignored; redirects
 * are followed by the browser (max_redirects = -1 asks for
 * redirect: "manual", which reports an opaque status 0), forbidden headers
 * (Host, Cookie, User-Agent, ...) are dropped, CORS decides which response
 * headers are visible, and version is always 11.
 */

#ifdef __EMSCRIPTEN__

#include "net.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <emscripten.h>

#include "net_sys.h"
#include "net_url.h"

#define DEFAULT_MAX_BODY_SIZE ((size_t)64 << 20)

struct http {
   int id; // the shim's fetch, 0 once finished
   void (*on_response)(http *h, const http_response *res, void *user_data);
   void (*on_data)(http *h, const char *data, size_t len, void *user_data);
   void (*on_done)(http *h, const http_response *res, const net_error *err,
                   void *user_data);
   void *user_data;
   size_t max_body;
   bool have_res;
   http_response res;
   char *head; // url, reason and headers for res, one allocation
   char *body; // buffered mode
   size_t body_len, body_cap;
   bool failed; // buffered body too large or out of memory
   net_error err;
};

/* Called by the shim; all on the main thread. Exported (KEEPALIVE) so the
 * JavaScript can reach them, and named for the net.h namespace. */

EMSCRIPTEN_KEEPALIVE void http_emscripten_response(http *h, int status,
                                                   const char *reason,
                                                   const char *headers,
                                                   const char *url);
EMSCRIPTEN_KEEPALIVE int http_emscripten_data(http *h, const char *data,
                                              size_t len);
EMSCRIPTEN_KEEPALIVE void http_emscripten_done(http *h, int code,
                                               const char *message);

void http_emscripten_response(http *h, int status, const char *reason,
                              const char *headers, const char *url) {
   size_t ul = strlen(url) + 1, rl = strlen(reason) + 1,
          hl = strlen(headers) + 1;
   h->head = NET_MALLOC(ul + rl + hl);
   if (!h->head) {
      h->failed = true;
      net_error_set(&h->err, NET_ERR_NOMEM, "out of memory");
      return;
   }
   memcpy(h->head, url, ul);
   memcpy(h->head + ul, reason, rl);
   memcpy(h->head + ul + rl, headers, hl);
   h->res = (http_response){
       .url = h->head,
       .status = status,
       .version = 11,
       .reason = h->head + ul,
       .headers = h->head + ul + rl,
       .headers_len = hl - 1,
   };
   h->have_res = true;
   if (h->on_response)
      h->on_response(h, &h->res, h->user_data);
}

// Returns 0 to stop the stream (the buffered body failed).
int http_emscripten_data(http *h, const char *data, size_t len) {
   if (h->failed)
      return false;
   if (h->on_data) {
      h->on_data(h, data, len, h->user_data);
      return true;
   }
   if (len > h->max_body - h->body_len) {
      h->failed = true;
      net_error_set(&h->err, NET_ERR_TOO_LARGE, "response body over %llu bytes",
                    (unsigned long long)h->max_body);
      return false;
   }
   if (h->body_len + len + 1 > h->body_cap) {
      size_t cap = h->body_cap ? h->body_cap : 4096;
      while (cap < h->body_len + len + 1)
         cap *= 2;
      char *p = NET_REALLOC(h->body, cap);
      if (!p) {
         h->failed = true;
         net_error_set(&h->err, NET_ERR_NOMEM, "out of memory");
         return false;
      }
      h->body = p;
      h->body_cap = cap;
   }
   memcpy(h->body + h->body_len, data, len);
   h->body_len += len;
   return true;
}

// code: NET_OK, or the NET_ERR_* the shim saw.
void http_emscripten_done(http *h, int code, const char *message) {
   h->id = 0;
   net_error *err = NULL;
   if (h->failed) {
      err = &h->err;
   } else if (code != NET_OK) {
      net_error_set(&h->err, code, "%s", message);
      err = &h->err;
   } else if (h->have_res && !h->on_data) {
      h->res.body = h->body ? h->body : "";
      h->res.body_len = h->body_len;
      if (h->body)
         h->body[h->body_len] = '\0';
   }
   if (h->on_done)
      h->on_done(h, h->have_res ? &h->res : NULL, err, h->user_data);
}

/* The shim */

// One table of running fetches, by id. Every call back into C first checks
// that the fetch is still in it, so nothing runs after http_free.
EM_JS_DEPS(webc_fetch, "$UTF8ToString,$stringToNewUTF8,malloc,free")

EM_JS(int, webc_fetch_start,
      (void *h, const char *url, const char *method, const char *headers,
       const void *body, size_t body_len, int manual, int timeout_ms),
      {
         const F = globalThis.webcFetch ||
                   (globalThis.webcFetch = {next : 1, live : new Map()});
         const id = F.next++;
         const ctl = new AbortController();
         F.live.set(id, ctl);
         const alive = () => F.live.has(id);
         let timer = 0;
         const finish = (code, msg) => {
            if (!alive())
               return;
            F.live.delete(id);
            clearTimeout(timer);
            const m = stringToNewUTF8(msg);
            _http_emscripten_done(h, code, m);
            _free(m);
         };
         const hdrs = new Headers();
         for (const line of UTF8ToString(headers).split("\n")) {
            const i = line.indexOf(":");
            if (i <= 0)
               continue;
            try {
               hdrs.append(line.slice(0, i).trim(), line.slice(i + 1).trim());
            } catch (e) {
               // a name or value fetch refuses: dropped, like forbidden ones
            }
         }
         const init = {
            method : UTF8ToString(method),
            headers : hdrs,
            signal : ctl.signal,
            redirect : manual ? "manual" : "follow",
         };
         if (body)
            init.body = HEAPU8.slice(body, body + body_len);
         if (timeout_ms > 0)
            timer = setTimeout(() => {
               finish(5, "request timed out after " + timeout_ms + " ms");
               ctl.abort();
            }, timeout_ms);
         fetch(UTF8ToString(url), init)
             .then(async (res) => {
                if (!alive())
                   return;
                let hs = "";
                res.headers.forEach((v, k) => { hs += k + ": " + v + "\r\n"; });
                const a = stringToNewUTF8(res.statusText || "");
                const b = stringToNewUTF8(hs);
                const c = stringToNewUTF8(res.url || "");
                _http_emscripten_response(h, res.status, a, b, c);
                _free(a);
                _free(b);
                _free(c);
                const reader = res.body ? res.body.getReader() : null;
                while (reader) {
                   let r;
                   try {
                      r = await reader.read();
                   } catch (e) {
                      finish(6, "reading the response: " + e.message); // CLOSED
                      return;
                   }
                   if (!alive()) {
                      reader.cancel().catch(() => {});
                      return;
                   }
                   if (r.done)
                      break;
                   const v = r.value;
                   const p = _malloc(v.length || 1);
                   HEAPU8.set(v, p);
                   const go = _http_emscripten_data(h, p, v.length);
                   _free(p);
                   if (!go || !alive()) {
                      ctl.abort();
                      if (!go)
                         finish(0, ""); // the C side has its own error
                      return;
                   }
                }
                finish(0, "");
             })
             .catch((e) => {
                // Network failure, CORS or a bad request: fetch can't tell
                // them apart.
                finish(2, "fetch failed: " + (e && e.message ? e.message : e));
             });
         return id;
      })

EM_JS(void, webc_fetch_abort, (int id), {
   const F = globalThis.webcFetch;
   const ctl = F && F.live.get(id);
   if (ctl) {
      F.live.delete(id);
      ctl.abort();
   }
})

// The shim passes the error codes as numbers.
_Static_assert(NET_ERR_CONNECT == 2 && NET_ERR_TIMEOUT == 5 &&
                   NET_ERR_CLOSED == 6,
               "update the codes in webc_fetch_start");

/* The public API */

http *http_start(const http_desc *desc, const http_request *req) {
   if (!req || !req->url)
      return NULL;
   net_url u;
   if (net_url_parse(req->url, &u) != 0)
      return NULL;
   bool is_http = u.scheme == NET_HTTP;
   net_url_free(&u);
   if (!is_http)
      return NULL;
   http_desc o = desc ? *desc : (http_desc){0};
   const char *method = req->method ? req->method : req->body ? "POST" : "GET";
   char m[16];
   size_t ml = strlen(method);
   if (ml == 0 || ml >= sizeof(m))
      return NULL;
   for (size_t i = 0; i <= ml; i++)
      m[i] = (char)toupper((unsigned char)method[i]);

   size_t hl = 1;
   for (int i = 0; req->headers && req->headers[i]; i++)
      hl += strlen(req->headers[i]) + 1;
   char *headers = NET_MALLOC(hl);
   http *h = NET_CALLOC(1, sizeof(*h));
   if (!headers || !h) {
      NET_FREE(headers);
      NET_FREE(h);
      return NULL;
   }
   size_t n = 0;
   for (int i = 0; req->headers && req->headers[i]; i++) {
      size_t k = strlen(req->headers[i]);
      memcpy(headers + n, req->headers[i], k);
      n += k;
      headers[n++] = '\n';
   }
   headers[n] = '\0';

   h->on_response = o.on_response;
   h->on_data = o.on_data;
   h->on_done = o.on_done;
   h->user_data = o.user_data;
   h->max_body = o.max_body_size ? o.max_body_size : DEFAULT_MAX_BODY_SIZE;
   // fetch copies the body before returning.
   h->id = webc_fetch_start(h, req->url, m, headers, req->body,
                            req->body ? req->body_len : 0,
                            o.max_redirects < 0,
                            o.timeout_ms > 0 ? o.timeout_ms : 0);
   NET_FREE(headers);
   return h;
}

void http_free(http *h) {
   if (!h)
      return;
   if (h->id)
      webc_fetch_abort(h->id);
   NET_FREE(h->head);
   NET_FREE(h->body);
   NET_FREE(h);
}

#endif
