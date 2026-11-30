/* The browser WebSocket backend under node: echo, subprotocol, binary, close,
 * a refused connection and websocket_close before open. Run by run.sh with
 * the port of server.mjs as argv[1]. */

#define WEBC_IMPLEMENTATION
#include "webc.h"

#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, step;
static char url[64], refused_url[64];

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static void next(void);

static void finish(void) {
   if (failures)
      fprintf(stderr, "%d failure(s)\n", failures);
   else
      printf("websocket_web_test: ok\n");
   // Leave from inside a WebSocket event: process.exit, not exit(), which
   // would throw ExitStatus through node's event dispatch.
   emscripten_run_script(failures ? "process.exit(1)" : "process.exit(0)");
}

/* 1: echo */

static int got;

static void echo_open(websocket *w, const char *protocol,
                      const http_response *res, void *ud) {
   (void)ud;
   CHECK(strcmp(protocol, "v2") == 0);
   CHECK(res->status == 101 && res->headers_len == 0);
   CHECK(websocket_buffered_amount(w) == 0);
   CHECK(!websocket_ping(w, "x", 1)); // no ping API in the browser
   CHECK(websocket_send_text(w, "hello", 5));
   CHECK(websocket_send_binary(w, "\0\1\2", 3));
}

static void echo_message(websocket *w, const char *data, size_t len,
                         bool binary, void *ud) {
   (void)ud;
   if (got == 0)
      CHECK(!binary && len == 5 && memcmp(data, "hello", 5) == 0);
   else
      CHECK(binary && len == 3 && memcmp(data, "\0\1\2", 3) == 0);
   if (++got == 2)
      websocket_close(w, WEBSOCKET_CLOSE_NORMAL, "bye");
}

static void echo_close(websocket *w, int code, const char *reason,
                       const net_error *err, void *ud) {
   (void)ud;
   CHECK(got == 2);
   CHECK(code == WEBSOCKET_CLOSE_NORMAL && strcmp(reason, "bye") == 0);
   CHECK(!err);
   CHECK(!websocket_send_text(w, "late", 4));
   websocket_free(w); // from inside the callback
   next();
}

/* 2: nothing listening */

static void refused_close(websocket *w, int code, const char *reason,
                          const net_error *err, void *ud) {
   (void)reason;
   (void)ud;
   CHECK(code == WEBSOCKET_CLOSE_ABNORMAL);
   CHECK(err && err->code == NET_ERR_CONNECT);
   websocket_free(w);
   next();
}

/* 3: websocket_close before open */

static bool opened;

static void early_open(websocket *w, const char *p, const http_response *r,
                       void *ud) {
   (void)w, (void)p, (void)r, (void)ud;
   opened = true;
}

static void early_close(websocket *w, int code, const char *reason,
                        const net_error *err, void *ud) {
   (void)ud;
   CHECK(!opened && !err);
   CHECK(code == 4000 && strcmp(reason, "never mind") == 0);
   websocket_free(w);
   next();
}

static void next(void) {
   websocket *w;
   switch (step++) {
   case 0:
      w = websocket_start(
          &(websocket_desc){.on_open = echo_open,
                            .on_message = echo_message,
                            .on_close = echo_close},
          &(websocket_request){.url = url,
                               .protocols = (const char *[]){"v2", "v1",
                                                             NULL}});
      CHECK(w != NULL);
      break;
   case 1:
      w = websocket_start(&(websocket_desc){.on_close = refused_close},
                          &(websocket_request){.url = refused_url});
      CHECK(w != NULL);
      break;
   case 2:
      w = websocket_start(
          &(websocket_desc){.on_open = early_open, .on_close = early_close},
          &(websocket_request){.url = url});
      CHECK(w != NULL);
      websocket_close(w, 4000, "never mind");
      break;
   default:
      CHECK(websocket_start(NULL, &(websocket_request){.url = "http://x/"}) ==
            NULL);
      finish();
   }
}

int main(int argc, char **argv) {
   if (argc < 3) {
      fprintf(stderr, "usage: websocket_web_test <port> <closed port>\n");
      return 1;
   }
   snprintf(url, sizeof(url), "ws://127.0.0.1:%s/", argv[1]);
   snprintf(refused_url, sizeof(refused_url), "ws://127.0.0.1:%s/", argv[2]);
   next();
   emscripten_exit_with_live_runtime();
}
