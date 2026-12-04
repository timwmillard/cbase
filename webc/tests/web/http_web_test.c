/* The browser HTTP backend under node: buffered and streamed bodies, status,
 * headers, POST, redirects, errors, the body limit and http_free mid-stream.
 * Run by run.sh with the port of server.mjs and a closed port. */

#include <stdlib.h>

static unsigned free_calls;

static void count_free(void *ptr) {
   if (ptr)
      free_calls++;
   free(ptr);
}

#define NET_MALLOC malloc
#define NET_REALLOC realloc
#define NET_FREE count_free
#define WEBC_IMPLEMENTATION
#include "webc.h"

#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, step;
static char base[64], closed_base[64];

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed (step %d)\n", __FILE__,      \
                 __LINE__, #cond, step - 1);                                   \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static void next(void);

typedef struct {
   int responses, pieces;
   char body[4096];
   size_t body_len;
   bool free_in_data;
} result;

static result r;

static bool header_is(const http_response *res, const char *name,
                      const char *want) {
   size_t len;
   const char *v = http_header(res, name, &len);
   return v && len == strlen(want) && memcmp(v, want, len) == 0;
}

static void on_response(http *h, const http_response *res, void *ud) {
   (void)h, (void)res, (void)ud;
   r.responses++;
}

static void on_data(http *h, const char *data, size_t len, void *ud) {
   (void)ud;
   r.pieces++;
   if (r.body_len + len < sizeof(r.body)) {
      memcpy(r.body + r.body_len, data, len);
      r.body_len += len;
      r.body[r.body_len] = '\0';
   }
   if (r.free_in_data) {
      http_free(h); // from inside a callback: no on_done
      emscripten_async_call((void (*)(void *))next, NULL, 300);
   }
}

static void check_done(http *h, const http_response *res, const net_error *err);

static void on_done(http *h, const http_response *res, const net_error *err,
                    void *ud) {
   (void)ud;
   check_done(h, res, err);
   unsigned before = free_calls;
   http_free(h);
   CHECK(free_calls == before); // the callback still owns its arguments
   next();
}

static void start(const char *path, const http_desc *o,
                  const http_request *q) {
   memset(&r, 0, sizeof(r));
   char url[128];
   snprintf(url, sizeof(url), "%s%s", base, path);
   http_desc d = o ? *o : (http_desc){0};
   d.on_response = on_response;
   d.on_done = on_done;
   http_request req = q ? *q : (http_request){0};
   req.url = url;
   CHECK(http_start(&d, &req) != NULL);
}

static void check_done(http *h, const http_response *res, const net_error *err) {
   (void)h;
   switch (step - 1) {
   case 0: // buffered
      CHECK(!err && res && res->status == 200 && r.responses == 1);
      CHECK(res->body && res->body_len == 11 &&
            strcmp(res->body, "hello world") == 0);
      CHECK(header_is(res, "x-test", "yes") && strstr(res->url, "/length"));
      break;
   case 1: // streamed, in pieces as they arrive
      CHECK(!err && res && !res->body);
      CHECK(strcmp(r.body, "data: 1\n\ndata: 2\n\ndata: [DONE]\n\n") == 0);
      CHECK(r.pieces >= 2);
      break;
   case 2: // 404 is not an error
      CHECK(!err && res && res->status == 404);
      CHECK(strcmp(res->reason, "Not Found") == 0);
      CHECK(res->body && strcmp(res->body, "nope") == 0);
      break;
   case 3: // POST with a header
      CHECK(!err && res && res->status == 201);
      CHECK(header_is(res, "x-method", "POST") && header_is(res, "x-test", "1"));
      CHECK(res->body && strcmp(res->body, "{\"a\":1}") == 0);
      break;
   case 4: // the browser follows redirects
      CHECK(!err && res && res->status == 200);
      CHECK(strstr(res->url, "/length") && strcmp(res->body, "hello world") == 0);
      break;
   case 5: // over max_body_size
      CHECK(err && err->code == NET_ERR_TOO_LARGE && res && !res->body);
      break;
   case 6: // nothing listening
      CHECK(err && err->code == NET_ERR_CONNECT && !res);
      break;
   case 7: // the total timeout, mid-body
      CHECK(err && err->code == NET_ERR_TIMEOUT && res && res->status == 200);
      CHECK(r.body_len > 0 && strstr(err->message, "after 200 ms"));
      break;
   default:
      CHECK(!"unexpected on_done");
   }
}

static void next(void) {
   switch (step++) {
   case 0:
      start("/length", NULL, NULL);
      break;
   case 1: {
      http_desc d = {.on_data = on_data};
      start("/chunked", &d, NULL);
      break;
   }
   case 2:
      start("/404", NULL, NULL);
      break;
   case 3: {
      const char *json = "{\"a\":1}";
      start("/echo", NULL,
            &(http_request){.headers = (const char *[]){"X-Test: 1", NULL},
                            .body = json,
                            .body_len = strlen(json)});
      break;
   }
   case 4:
      start("/redirect", NULL, NULL);
      break;
   case 5:
      start("/length", &(http_desc){.max_body_size = 5}, NULL);
      break;
   case 6: {
      memset(&r, 0, sizeof(r));
      char url[128];
      snprintf(url, sizeof(url), "%s/", closed_base);
      CHECK(http_start(&(http_desc){.on_done = on_done},
                       &(http_request){.url = url}) != NULL);
      break;
   }
   case 7:
      start("/forever", &(http_desc){.on_data = on_data, .timeout_ms = 200},
            NULL);
      break;
   case 8: // http_free from on_data: no more callbacks
      start("/forever", &(http_desc){.on_data = on_data}, NULL);
      r.free_in_data = true;
      break;
   case 9:
      CHECK(r.pieces == 1); // nothing after http_free
      CHECK(http_start(NULL, &(http_request){.url = "ws://x/"}) == NULL);
      if (failures)
         fprintf(stderr, "%d failure(s)\n", failures);
      else
         printf("http_web_test: ok\n");
      emscripten_run_script(failures ? "process.exit(1)" : "process.exit(0)");
   }
}

int main(int argc, char **argv) {
   if (argc < 3) {
      fprintf(stderr, "usage: http_web_test <port> <closed port>\n");
      return 1;
   }
   snprintf(base, sizeof(base), "http://127.0.0.1:%s", argv[1]);
   snprintf(closed_base, sizeof(closed_base), "http://127.0.0.1:%s", argv[2]);
   next();
   emscripten_exit_with_live_runtime();
}
