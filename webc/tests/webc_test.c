// webc.h as an app uses it: this file includes only the API, and the
// implementation is built in another translation unit (webc_impl.c). The
// behaviour itself is covered by the other tests.
#include "webc.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static void on_event(event_source_parser *p, const event_source_event *ev,
                     void *user) {
   (void)p;
   int *n = user;
   (*n)++;
   CHECK(strcmp(ev->type, "message") == 0 && strcmp(ev->id, "") == 0);
   CHECK(ev->len == 2 && strcmp(ev->data, "hi") == 0);
}

int main(void) {
   event_source_parser p;
   int events = 0;
   event_source_init(
       &p, &(event_source_desc){.on_event = on_event, .user_data = &events});
   CHECK(event_source_feed(&p, "data: hi\n\n", 10));
   CHECK(events == 1);
   event_source_free(&p);

   CHECK(http_start(NULL, &(http_request){.url = "not a url"}) == NULL);
   http_close_idle(); // nothing kept: a no-op
   CHECK(websocket_start(NULL, &(websocket_request){.url = "not a url"}) ==
         NULL);

   if (failures) {
      fprintf(stderr, "%d failure(s)\n", failures);
      return 1;
   }
   printf("webc.h: ok\n");
   return 0;
}
