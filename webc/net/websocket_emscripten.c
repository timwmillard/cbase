/* WebSocket client for the browser (Emscripten): websocket_* from net.h on
 * the browser's own WebSocket, through emscripten/websocket.h. Replaces
 * websocket.c and the native core under __EMSCRIPTEN__.
 *
 * Callbacks run on the browser's main thread, between frames, instead of on
 * a network thread; code that hands them off (README, "Threads and render
 * loops") works on both. The browser owns the handshake, pings and limits,
 * so websocket_request.headers, connect_timeout_ms, ping_interval_ms and
 * max_message_size are ignored here.
 */

#ifdef __EMSCRIPTEN__

#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <emscripten/websocket.h>

#include "net_sys.h"
#include "net_url.h"

struct websocket {
   EMSCRIPTEN_WEBSOCKET_T ws;
   void (*on_open)(websocket *w, const char *protocol, const http_response *res,
                   void *user_data);
   void (*on_message)(websocket *w, const char *data, size_t len, bool binary,
                      void *user_data);
   void (*on_close)(websocket *w, int code, const char *reason,
                    const net_error *err, void *user_data);
   void *user_data;
   size_t max_send;
   char *url;
   bool open, closing, closed, failed;
   int close_code; // what websocket_close asked for
   char close_reason[124];
};

// Main thread only, like every callback here.
static void report_close(websocket *w, int code, const char *reason,
                         const net_error *err) {
   w->open = false;
   w->closing = true;
   if (w->closed)
      return;
   w->closed = true;
   if (w->on_close)
      w->on_close(w, code, reason, err, w->user_data);
}

static bool on_open(int type, const EmscriptenWebSocketOpenEvent *e,
                    void *ud) {
   (void)type;
   (void)e;
   websocket *w = ud;
   if (w->closing)
      return true; // websocket_close came first; onclose follows
   w->open = true;
   char protocol[128] = "";
   int len = 0;
   if (emscripten_websocket_get_protocol_length(w->ws, &len) ==
           EMSCRIPTEN_RESULT_SUCCESS &&
       len > 0 && len <= (int)sizeof(protocol))
      emscripten_websocket_get_protocol(w->ws, protocol, (int)sizeof(protocol));
   // The browser shows no handshake headers.
   http_response res = {
       .url = w->url,
       .status = 101,
       .version = 11,
       .reason = "Switching Protocols",
       .headers = "",
   };
   if (w->on_open)
      w->on_open(w, protocol, &res, w->user_data);
   return true;
}

static bool on_message(int type, const EmscriptenWebSocketMessageEvent *e,
                       void *ud) {
   (void)type;
   websocket *w = ud;
   if (!w->open || !w->on_message)
      return true;
   size_t len = e->numBytes;
   if (e->isText && len > 0)
      len--; // text arrives NUL-terminated, and numBytes counts the NUL
   w->on_message(w, len ? (const char *)e->data : "", len, !e->isText,
                 w->user_data);
   return true;
}

// onerror says nothing (the browser hides the cause) and onclose follows.
static bool on_error(int type, const EmscriptenWebSocketErrorEvent *e,
                     void *ud) {
   (void)type;
   (void)e;
   ((websocket *)ud)->failed = true;
   return true;
}

static bool on_close(int type, const EmscriptenWebSocketCloseEvent *e,
                     void *ud) {
   (void)type;
   websocket *w = ud;
   bool was_open = w->open;
   int code = e->code ? e->code : WEBSOCKET_CLOSE_ABNORMAL;
   if (!was_open && w->closing) {
      // Closed before it opened, as native: the code we asked for, no error.
      report_close(w, w->close_code, w->close_reason, NULL);
      return true;
   }
   if (e->wasClean && !w->failed) {
      report_close(w, code, e->reason, NULL);
      return true;
   }
   net_error err;
   if (!was_open)
      net_error_set(&err, NET_ERR_CONNECT, "couldn't reach the server");
   else
      net_error_set(&err, NET_ERR_CLOSED, "connection lost (%d)", code);
   report_close(w, code, e->reason, &err);
   return true;
}

// "a", "b" -> "a,b" in out; false if it doesn't fit.
static bool join_protocols(const char *const *list, char *out, size_t cap) {
   size_t n = 0;
   out[0] = '\0';
   for (int i = 0; list && list[i]; i++) {
      int m = snprintf(out + n, cap - n, "%s%s", i ? "," : "", list[i]);
      if (m < 0 || (size_t)m >= cap - n)
         return false;
      n += (size_t)m;
   }
   return true;
}

websocket *websocket_start(const websocket_desc *desc,
                           const websocket_request *req) {
   if (!req || !req->url || !emscripten_websocket_is_supported())
      return NULL;
   net_url u;
   if (net_url_parse(req->url, &u) != 0)
      return NULL;
   bool ws = u.scheme == NET_WS;
   char *url = ws ? net_url_string(&u) : NULL;
   net_url_free(&u);
   websocket_desc o = desc ? *desc : (websocket_desc){0};
   websocket *w = NET_CALLOC(1, sizeof(*w));
   char *protocols = NET_MALLOC(4096);
   if (!url || !w || !protocols ||
       !join_protocols(req->protocols, protocols, 4096)) {
      NET_FREE(url);
      NET_FREE(w);
      NET_FREE(protocols);
      return NULL;
   }
   w->url = url;
   w->on_open = o.on_open;
   w->on_message = o.on_message;
   w->on_close = o.on_close;
   w->user_data = o.user_data;
   w->max_send = o.max_send_buffer;

   EmscriptenWebSocketCreateAttributes attrs;
   emscripten_websocket_init_create_attributes(&attrs);
   attrs.url = w->url;
   attrs.protocols = protocols[0] ? protocols : NULL;
   attrs.createOnMainThread = true;
   w->ws = emscripten_websocket_new(&attrs);
   NET_FREE(protocols);
   if (w->ws <= 0) {
      NET_FREE(w->url);
      NET_FREE(w);
      return NULL;
   }
   emscripten_websocket_set_onopen_callback(w->ws, w, on_open);
   emscripten_websocket_set_onmessage_callback(w->ws, w, on_message);
   emscripten_websocket_set_onerror_callback(w->ws, w, on_error);
   emscripten_websocket_set_onclose_callback(w->ws, w, on_close);
   return w;
}

bool websocket_ping(websocket *w, const void *data, size_t len) {
   (void)w, (void)data, (void)len;
   return false; // the browser's WebSocket has no ping
}

size_t websocket_buffered_amount(websocket *w) {
   size_t n = 0;
   emscripten_websocket_get_buffered_amount(w->ws, &n);
   return n;
}

static bool can_send(websocket *w, size_t len) {
   if (!w->open || w->closing)
      return false;
   if (!w->max_send)
      return true;
   size_t queued = websocket_buffered_amount(w);
   return len <= w->max_send && queued <= w->max_send - len;
}

bool websocket_send_text(websocket *w, const char *data, size_t len) {
   if (!can_send(w, len))
      return false;
   // send_utf8_text wants a C string; messages are not NUL-terminated.
   char *text = NET_MALLOC(len + 1);
   if (!text)
      return false;
   memcpy(text, data, len);
   text[len] = '\0';
   EMSCRIPTEN_RESULT r = emscripten_websocket_send_utf8_text(w->ws, text);
   NET_FREE(text);
   return r == EMSCRIPTEN_RESULT_SUCCESS;
}

bool websocket_send_binary(websocket *w, const void *data, size_t len) {
   if (!can_send(w, len) || len > UINT32_MAX)
      return false;
   return emscripten_websocket_send_binary(w->ws, (void *)data,
                                           (uint32_t)len) ==
          EMSCRIPTEN_RESULT_SUCCESS;
}

void websocket_close(websocket *w, int code, const char *reason) {
   if (w->closing)
      return;
   w->closing = true;
   w->close_code = code;
   snprintf(w->close_reason, sizeof(w->close_reason), "%s",
            reason ? reason : "");
   // Browsers only let scripts send 1000 and 3000-4999.
   unsigned short c =
       code == 1000 || (code >= 3000 && code <= 4999) ? (unsigned short)code
                                                      : 1000;
   emscripten_websocket_close(w->ws, c, w->close_reason);
}

void websocket_free(websocket *w) {
   if (!w)
      return;
   // delete drops the handlers, so no callback runs after this.
   if (!w->closed)
      emscripten_websocket_close(w->ws, 1000, "");
   emscripten_websocket_delete(w->ws);
   NET_FREE(w->url);
   NET_FREE(w);
}

#endif
