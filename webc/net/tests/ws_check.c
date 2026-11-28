/* ws_check <url> [message]: connects, sends message (default "hello"),
 * prints what comes back and exits 0 once it is echoed and the connection
 * closed cleanly. For checking by hand against real servers (wss://, the
 * certificate failure cases); make -C net/tests check-live runs a few. */

#define _POSIX_C_SOURCE 200809L

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "net/net.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static const char *message = "hello";
static bool echoed, closed, clean;

static void on_open(websocket *w, const char *protocol,
                    const http_response *res, void *user) {
   (void)user;
   printf("open: %d, protocol \"%s\"\n", res->status, protocol);
   websocket_send_text(w, message, strlen(message));
}

static void on_message(websocket *w, const char *data, size_t len,
                       bool binary, void *user) {
   (void)user;
   printf("%s: %.*s\n", binary ? "binary" : "text", (int)len, data);
   if (!binary && len == strlen(message) && memcmp(data, message, len) == 0) {
      pthread_mutex_lock(&lock);
      echoed = true;
      pthread_mutex_unlock(&lock);
      websocket_close(w, WEBSOCKET_CLOSE_NORMAL, "bye");
   }
}

static void on_close(websocket *w, int code, const char *reason,
                     const net_error *err, void *user) {
   (void)w, (void)user;
   if (err)
      printf("error %d: %s\n", err->code, err->message);
   printf("close: %d %s\n", code, reason);
   pthread_mutex_lock(&lock);
   closed = true;
   clean = !err;
   pthread_cond_signal(&cond);
   pthread_mutex_unlock(&lock);
}

int main(int argc, char **argv) {
   if (argc < 2) {
      fprintf(stderr, "usage: ws_check <url> [message]\n");
      return 2;
   }
   if (argc > 2)
      message = argv[2];
   setvbuf(stdout, NULL, _IOLBF, 0);
   websocket *w = websocket_start(
       &(websocket_desc){.on_open = on_open,
                         .on_message = on_message,
                         .on_close = on_close},
       &(websocket_request){.url = argv[1]});
   if (!w) {
      fprintf(stderr, "bad url\n");
      return 2;
   }
   pthread_mutex_lock(&lock);
   while (!closed)
      pthread_cond_wait(&cond, &lock);
   bool ok = echoed && clean;
   pthread_mutex_unlock(&lock);
   websocket_free(w);
   return ok ? 0 : 1;
}
