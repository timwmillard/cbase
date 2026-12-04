// webc.h with NET_MALLOC / NET_REALLOC / NET_FREE: every allocation the
// library makes goes through them, and is given back.

// The allocator below needs <stdlib.h> before webc.h, so set the feature
// macro webc.h would set itself (glibc hides POSIX names under -std=c11).
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE // and keep Apple's own names
#endif
#include <stdio.h>
#include <stdlib.h>

static long live, total;

static void *my_malloc(size_t n) {
   void *p = malloc(n);
   if (p)
      live++, total++;
   return p;
}
static void *my_realloc(void *p, size_t n) {
   void *q = realloc(p, n);
   if (q && !p)
      live++, total++;
   return q;
}
static void my_free(void *p) {
   if (p)
      live--;
   free(p);
}

#define NET_MALLOC(n)     my_malloc(n)
#define NET_REALLOC(p, n) my_realloc(p, n)
#define NET_FREE(p)       my_free(p)
#define WEBC_IMPLEMENTATION
#include "webc.h"

static void on_event(event_source_parser *p, const event_source_event *ev,
                     void *ud) {
   (void)p, (void)ev;
   ++*(int *)ud;
}

int main(void) {
   int events = 0;
   event_source_parser p;
   event_source_init(&p, &(event_source_desc){.on_event = on_event,
                                              .user_data = &events});
   event_source_feed(&p, "id: 1\ndata: a\ndata: b\n\n", 23);
   event_source_free(&p);
   // A request that fails before any I/O still allocates and frees.
   http *h = http_start(NULL, &(http_request){.url = "ftp://x/"});
   if (events != 1 || h || total == 0 || live != 0) {
      fprintf(stderr, "webc_alloc_test: events=%d total=%ld live=%ld\n",
              events, total, live);
      return 1;
   }
   printf("webc_alloc_test: ok (%ld allocations)\n", total);
   return 0;
}
