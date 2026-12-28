#include "tracker.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// base.h keeps arena_region's layout in its implementation section. The
// tracker reads region headers, so it repeats the definition here; it must
// match base.h exactly (tracker_test checks the sizes it implies).
struct arena_region {
   arena_region *next;
   usize len;
   usize cap;
   uptr data[];
};

static int count_regions(const arena *a) {
   int n = 0;
   for (const arena_region *r = a->start; r; r = r->next)
      n++;
   return n;
}

static int region_index(const arena *a, const arena_region *want) {
   int i = 0;
   for (const arena_region *r = a->start; r; r = r->next, i++)
      if (r == want)
         return i;
   return -1;
}

void tracker_init(tracker *t) {
   memset(t, 0, sizeof *t);
   t->blocks = block_list_init(&t->book);
   t->log = string_list_init(&t->book);
   t->xs = u64_list_init(&t->a);
   t->next_id = 1;
}

void tracker_free(tracker *t) {
   arena_release(&t->a);
   arena_release(&t->book);
}

void tracker_clear(tracker *t) {
   tracker_free(t);
   tracker_init(t);
}

int tracker_regions(const tracker *t, region_info *out, int max) {
   int n = 0;
   for (const arena_region *r = t->a.start; r && n < max; r = r->next, n++)
      out[n] = (region_info){
          .addr = r, .data = (const u8 *)r->data, .cap = r->cap, .len = r->len};
   return n;
}

int tracker_end_region(const tracker *t) {
   return t->a.end ? region_index(&t->a, t->a.end) : -1;
}

bool tracker_place(const tracker *t, const u8 *p, int *region, usize *off) {
   int i = 0;
   for (const arena_region *r = t->a.start; r; r = r->next, i++) {
      const u8 *data = (const u8 *)r->data;
      if (p >= data && p < data + r->cap * ARENA_WORD) {
         *region = i;
         *off = (usize)(p - data) / ARENA_WORD;
         return true;
      }
   }
   return false;
}

bool tracker_mark(const tracker *t, int i, int *region, usize *len) {
   if (i < 0 || i >= t->ntemps || !t->temps[i].region)
      return false;
   *region = region_index(&t->a, t->temps[i].region);
   *len = t->temps[i].len;
   return *region >= 0;
}

block *tracker_find(tracker *t, u64 id) {
   for (usize i = 0; i < t->blocks.len; i++)
      if (t->blocks.items[i].id == id)
         return &t->blocks.items[i];
   return NULL;
}

// Drop blocks a reset, temp scope or release has handed back: their start is
// now at or past their region's len, or in no region at all.
static void prune(tracker *t) {
   usize keep = 0;
   bool list_alive = false;
   for (usize i = 0; i < t->blocks.len; i++) {
      block b = t->blocks.items[i];
      int r;
      usize off;
      if (!tracker_place(t, b.ptr, &r, &off))
         continue;
      region_info info[TRACKER_MAX_REGIONS];
      int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
      if (r >= n || off >= info[r].len)
         continue;
      if (b.kind == KIND_LIST && !b.stale && b.ptr == (u8 *)t->xs.items)
         list_alive = true;
      t->blocks.items[keep++] = b;
   }
   t->blocks.len = keep;
   if (t->last && !tracker_find(t, t->last))
      t->last = 0;
   // The list's storage was reclaimed: in C it would now dangle, so start a
   // fresh one rather than write through it.
   if (t->xs.items && !list_alive)
      t->xs = u64_list_init(&t->a);
}

static u64 record(tracker *t, const void *p, usize bytes, block_kind kind,
                  u64 id, string call) {
   block_list_push(&t->blocks,
                   (block){.id = id,
                           .ptr = p,
                           .bytes = bytes,
                           .words = (bytes + ARENA_WORD - 1) / ARENA_WORD,
                           .kind = kind,
                           .call = call});
   t->last = id;
   return id;
}

// Log `call`, with where the newest block landed and any region malloc'd.
static void finish(tracker *t, int regions_before, string call) {
   prune(t);
   int regions = count_regions(&t->a);
   string_builder sb = sb_init(&t->book);
   sb_append(&sb, call);
   block *b = t->last ? tracker_find(t, t->last) : NULL;
   int r;
   usize off;
   if (b && b->call.data == call.data && tracker_place(t, b->ptr, &r, &off))
      sb_appendf(&sb, "  // %p  region %d +%zu", (const void *)b->ptr, r,
                 off * ARENA_WORD);
   if (regions > regions_before) {
      region_info info[TRACKER_MAX_REGIONS];
      int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
      t->mallocs += regions - regions_before;
      sb_appendf(&sb, "  // malloc(%zu)",
                 sizeof(arena_region) + info[n - 1].cap * ARENA_WORD);
   }
   // sb_cstr NUL-terminates, so the UI can hand log lines straight to CUI.
   const char *line = sb_cstr(&sb);
   string_list_push(&t->log, (string){line, sb.len});
}

static void note(tracker *t, string line) {
   string_list_push(&t->log, line);
}

void tracker_alloc(tracker *t, usize bytes) {
   int before = count_regions(&t->a);
   u64 id = t->next_id++;
   void *p = arena_alloc(&t->a, bytes);
   string call = stringf(&t->book, "void *p%llu = arena_alloc(&a, %zu);",
                         (unsigned long long)id, bytes);
   record(t, p, bytes, KIND_ALLOC, id, call);
   finish(t, before, call);
}

void tracker_calloc(tracker *t, usize bytes) {
   int before = count_regions(&t->a);
   u64 id = t->next_id++;
   void *p = arena_calloc(&t->a, bytes);
   string call = stringf(&t->book, "u8 *p%llu = arena_array(&a, u8, %zu);",
                         (unsigned long long)id, bytes);
   record(t, p, bytes, KIND_CALLOC, id, call);
   finish(t, before, call);
}

void tracker_sprintf(tracker *t) {
   int before = count_regions(&t->a);
   u64 id = t->next_id++;
   t->frame++;
   char *p = arena_sprintf(&t->a, "frame %d", t->frame);
   string call =
       stringf(&t->book, "char *p%llu = arena_sprintf(&a, \"frame %%d\", %d);",
               (unsigned long long)id, t->frame);
   record(t, p, strlen(p) + 1, KIND_TEXT, id, call);
   finish(t, before, call);
}

static block *grow_target(tracker *t, u64 id) {
   block *b = tracker_find(t, id);
   if (b && !b->stale && b->kind != KIND_LIST)
      return b;
   for (usize i = t->blocks.len; i-- > 0;) {
      b = &t->blocks.items[i];
      if (!b->stale && b->kind != KIND_LIST)
         return b;
   }
   return NULL;
}

void tracker_grow(tracker *t, u64 id) {
   block *old = grow_target(t, id);
   if (!old) {
      note(t, S("// nothing live to realloc"));
      return;
   }
   int before = count_regions(&t->a);
   u64 old_id = old->id;
   usize from = old->bytes, to = from ? from * 2 : ARENA_WORD;
   u64 nid = t->next_id++;
   void *p = arena_realloc(&t->a, (void *)old->ptr, from, to);
   string call =
       stringf(&t->book, "void *p%llu = arena_realloc(&a, p%llu, %zu, %zu);",
               (unsigned long long)nid, (unsigned long long)old_id, from, to);
   // `old` may move when the block list grows; mark it stale first.
   if (p != old->ptr)
      old->stale = true;
   record(t, p, to, KIND_REALLOC, nid, call);
   finish(t, before, call);
}

void tracker_push(tracker *t, int n) {
   int before = count_regions(&t->a);
   string call = {0};
   for (int i = 0; i < n; i++) {
      const u8 *items = (const u8 *)t->xs.items;
      usize cap = t->xs.cap;
      u64_list_push(&t->xs, 1000 + t->xs.len);
      if ((const u8 *)t->xs.items == items)
         continue;
      for (usize j = 0; j < t->blocks.len; j++)
         if (t->blocks.items[j].ptr == items)
            t->blocks.items[j].stale = true;
      u64 id = t->next_id++;
      call = stringf(&t->book,
                     "xs.items = list_grow(...);  // cap %zu -> %zu, p%llu",
                     cap, t->xs.cap, (unsigned long long)id);
      record(t, t->xs.items, t->xs.cap * sizeof(u64), KIND_LIST, id, call);
   }
   note(t, stringf(&t->book, "u64_list_push(&xs, v);  // x%d: len %zu, cap %zu",
                   n, t->xs.len, t->xs.cap));
   if (call.data)
      finish(t, before, call);
}

void tracker_temp_begin(tracker *t) {
   if (t->ntemps == TRACKER_MAX_TEMPS) {
      note(t, S("// too many temp scopes"));
      return;
   }
   t->temps[t->ntemps++] = arena_temp_begin(&t->a);
   note(t,
        stringf(&t->book, "arena_temp t%d = arena_temp_begin(&a);", t->ntemps));
}

void tracker_temp_end(tracker *t) {
   if (t->ntemps == 0) {
      note(t, S("// no open temp scope"));
      return;
   }
   arena_temp_end(t->temps[--t->ntemps]);
   prune(t);
   note(t, stringf(&t->book, "arena_temp_end(t%d);", t->ntemps + 1));
}

void tracker_reset(tracker *t) {
   arena_reset(&t->a);
   t->ntemps = 0;
   prune(t);
   note(t, S("arena_reset(&a);"));
}

void tracker_release(tracker *t) {
   int n = count_regions(&t->a);
   arena_release(&t->a);
   t->frees += n;
   t->ntemps = 0;
   prune(t);
   note(t, n ? stringf(&t->book, "arena_release(&a);  // free x%d", n)
             : S("arena_release(&a);"));
}

tracker_stats tracker_stats_of(const tracker *t) {
   tracker_stats s = {0};
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
   int end = tracker_end_region(t);
   s.regions = (usize)n;
   for (int i = 0; i < n; i++) {
      s.reserved += sizeof(arena_region) + info[i].cap * ARENA_WORD;
      s.used += info[i].len * ARENA_WORD;
      usize tail = (info[i].cap - info[i].len) * ARENA_WORD;
      if (i < end)
         s.stranded += tail;
      else
         s.free += tail;
   }
   for (usize i = 0; i < t->blocks.len; i++) {
      const block *b = &t->blocks.items[i];
      if (b->stale) {
         s.stale += b->words * ARENA_WORD;
      } else {
         s.live += b->bytes;
         s.padding += b->words * ARENA_WORD - b->bytes;
      }
   }
   return s;
}
