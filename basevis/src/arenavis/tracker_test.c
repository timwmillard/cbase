// Checks the tracker against the real base.h arena: the region layout it
// reads, and the behaviour the UI explains (rounding, spilling, realloc,
// reset, temp scopes, list growth).
#include "tracker.h"

#include <stdio.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

static region_info region(const tracker *t, int i) {
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
   return i < n ? info[i] : (region_info){0};
}

static int nregions(const tracker *t) {
   region_info info[TRACKER_MAX_REGIONS];
   return tracker_regions(t, info, TRACKER_MAX_REGIONS);
}

static const usize DEFAULT_CAP =
    ARENA_REGION_DEFAULT_SIZE_BYTES / sizeof(uptr) - 3;

static void test_layout(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 24);
   region_info r = region(&t, 0);
   // The first pointer sits right after the header the tracker assumes.
   CHECK(t.blocks.items[0].ptr == r.data);
   CHECK(r.data - (const u8 *)r.addr == 3 * sizeof(uptr));
   CHECK(r.cap == DEFAULT_CAP);
   CHECK(r.len == 3);
   tracker_free(&t);
}

static void test_rounding_and_spill(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 24);
   tracker_alloc(&t, 100);
   CHECK(region(&t, 0).len == 3 + 13);
   tracker_alloc(&t, 4064);
   CHECK(nregions(&t) == 2);
   CHECK(tracker_end_region(&t) == 1);
   CHECK(t.mallocs == 2);
   tracker_stats s = tracker_stats_of(&t);
   CHECK(s.stranded == (DEFAULT_CAP - 16) * sizeof(uptr));
   CHECK(s.padding == 4);
   tracker_free(&t);
}

static void test_oversized(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 6144);
   CHECK(region(&t, 0).cap == 6144 / sizeof(uptr));
   CHECK(region(&t, 0).len == region(&t, 0).cap);
   tracker_free(&t);
}

static void test_realloc_leaves_stale(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 64);
   tracker_grow(&t, 1);
   CHECK(t.blocks.len == 2);
   CHECK(t.blocks.items[0].stale);
   CHECK(t.blocks.items[1].bytes == 128);
   tracker_stats s = tracker_stats_of(&t);
   CHECK(s.stale == 64 && s.live == 128);
   tracker_free(&t);
}

static void test_reset_reuses_regions(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 4000);
   tracker_alloc(&t, 4000);
   tracker_reset(&t);
   CHECK(t.blocks.len == 0);
   CHECK(nregions(&t) == 2 && tracker_end_region(&t) == 0);
   tracker_alloc(&t, 4000);
   tracker_alloc(&t, 4000);
   CHECK(nregions(&t) == 2 && t.mallocs == 2);
   tracker_free(&t);
}

static void test_temp_scope(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 16);
   tracker_temp_begin(&t);
   int r;
   usize len;
   CHECK(tracker_mark(&t, 0, &r, &len) && r == 0 && len == 2);
   tracker_alloc(&t, 32);
   tracker_alloc(&t, 4064);
   CHECK(nregions(&t) == 2);
   tracker_temp_end(&t);
   CHECK(nregions(&t) == 2);
   CHECK(region(&t, 0).len == 2 && region(&t, 1).len == 0);
   CHECK(t.blocks.len == 1);
   tracker_free(&t);
}

static void test_list_growth(void) {
   tracker t;
   tracker_init(&t);
   tracker_push(&t, 9);
   CHECK(t.xs.len == 9 && t.xs.cap == 16);
   CHECK(t.blocks.len == 2);
   CHECK(t.blocks.items[0].stale && t.blocks.items[0].bytes == 64);
   CHECK(t.blocks.items[1].bytes == 128);
   CHECK(t.xs.items[8] == 1008);
   // Rewinding past the list's storage starts a fresh list.
   tracker_reset(&t);
   CHECK(t.xs.items == NULL && t.xs.len == 0);
   tracker_free(&t);
}

static void test_release(void) {
   tracker t;
   tracker_init(&t);
   tracker_alloc(&t, 6144);
   tracker_alloc(&t, 10);
   tracker_release(&t);
   CHECK(nregions(&t) == 0 && t.blocks.len == 0 && t.frees == 2);
   tracker_free(&t);
}

int main(void) {
   test_layout();
   test_rounding_and_spill();
   test_oversized();
   test_realloc_leaves_stale();
   test_reset_reuses_regions();
   test_temp_scope();
   test_list_growth();
   test_release();
   if (failures) {
      fprintf(stderr, "%d check(s) failed\n", failures);
      return 1;
   }
   printf("tracker_test: all checks passed\n");
   return 0;
}
