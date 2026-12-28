// arenavis: a window onto base.h's arena.
//
// The app owns one real `arena` (through tracker.c), runs base.h calls on it
// from the buttons and the guided tour, and draws what the arena's region
// headers say after each call: every region to scale, one region word by
// word, the block under the pointer and the C that made it.
#include "tracker.h"

#include "vis.h"

#include <stdio.h>

typedef enum {
   OP_ALLOC,
   OP_CALLOC,
   OP_SPRINTF,
   OP_GROW,
   OP_PUSH,
   OP_TEMP_BEGIN,
   OP_TEMP_END,
   OP_RESET,
   OP_RELEASE
} op_kind;

typedef struct {
   op_kind op;
   usize arg;
   const char *caption;
} tour_step;

static const tour_step TOUR[] = {
    {OP_ALLOC, 24,
     "The first arena_alloc mallocs a 4096-byte region. Its 24-byte header "
     "(next, len, cap) leaves 509 words for data. Allocating is a pointer "
     "bump."},
    {OP_ALLOC, 100,
     "Sizes round up to whole 8-byte words: 100 bytes take 13 words (104 B). "
     "The 4 spare bytes show up as padding."},
    {OP_CALLOC, 64,
     "arena_new and arena_array call arena_calloc: the same bump, then a "
     "memset to zero. The bytes panel shows the zeros."},
    {OP_SPRINTF, 0,
     "arena_sprintf measures with vsnprintf, then allocates len + 1 for the "
     "NUL. The arena owns the string."},
    {OP_PUSH, 1,
     "The first push into a LIST allocates LIST_INIT_CAP = 8 elements "
     "(64 B)."},
    {OP_PUSH, 8,
     "A 9th element doubles capacity to 16. arena_realloc never grows in "
     "place: it copies into a new 128 B block and the old 64 B stays behind, "
     "stale, until a reset."},
    {OP_TEMP_BEGIN, 0,
     "arena_temp_begin remembers end and end->len. Everything after this "
     "mark is scratch."},
    {OP_ALLOC, 1024,
     "Scratch work allocates as usual: 1 KiB of the same region."},
    {OP_ALLOC, 3072,
     "3 KiB does not fit in what is left, so a second region is malloc'd and "
     "linked after the first. The first region's unused tail is stranded: "
     "end never walks back."},
    {OP_TEMP_END, 0,
     "arena_temp_end rewinds end and its len to the mark. Region 1 empties "
     "but is kept for reuse; nothing is freed."},
    {OP_ALLOC, 6144,
     "6 KiB is bigger than a default region. arena_alloc walks end forward "
     "past region 1 (too small), then mallocs a region sized for the "
     "request."},
    {OP_ALLOC, 512,
     "end now sits on the full oversized region, so this mallocs again. "
     "Region 1 stays empty until a reset brings end back to start."},
    {OP_RESET, 0,
     "arena_reset sets every len to 0 and end to start. All four regions "
     "stay allocated, ready for the next frame."},
    {OP_ALLOC, 3072,
     "After a reset the same memory is handed out again from region 0, with "
     "no malloc. arena_alloc does not zero it: the bytes panel shows what "
     "was there before."},
    {OP_RELEASE, 0,
     "arena_release frees every region. The arena is back to {0}."},
};

#define INTRO                                                                  \
   "Press Next step to walk through base.h's arena, or drive it with the "     \
   "buttons. Click a block to inspect it, or a region to map its words."

typedef struct {
   tracker t;
   u64 selected; // block id, 0 for none
   int look;     // region the word map shows when nothing is selected
   int tour;     // steps of TOUR run so far
   const char *caption;
} app_state;

static app_state app;

static void run_op(app_state *s, op_kind op, usize arg) {
   tracker *t = &s->t;
   u64 last = t->last;
   switch (op) {
   case OP_ALLOC:
      tracker_alloc(t, arg);
      break;
   case OP_CALLOC:
      tracker_calloc(t, arg);
      break;
   case OP_SPRINTF:
      tracker_sprintf(t);
      break;
   case OP_GROW:
      tracker_grow(t, s->selected);
      break;
   case OP_PUSH:
      tracker_push(t, (int)arg);
      break;
   case OP_TEMP_BEGIN:
      tracker_temp_begin(t);
      break;
   case OP_TEMP_END:
      tracker_temp_end(t);
      break;
   case OP_RESET:
      tracker_reset(t);
      break;
   case OP_RELEASE:
      tracker_release(t);
      break;
   }
   if (t->last && t->last != last) {
      s->selected = t->last;
      s->look = -1;
   }
   if (s->selected && !tracker_find(t, s->selected))
      s->selected = 0;
}

static void tour_next(app_state *s) {
   int n = (int)ARRAY_SIZE(TOUR);
   if (s->tour >= n) {
      tracker_release(&s->t);
      s->tour = 0;
   }
   run_op(s, TOUR[s->tour].op, TOUR[s->tour].arg);
   s->caption = TOUR[s->tour].caption;
   s->tour++;
}

static void start_over(app_state *s) {
   tracker_clear(&s->t);
   s->selected = 0;
   s->look = -1;
   s->tour = 0;
   s->caption = INTRO;
}

// --------------------------------------------------------------- reading

static const char *size_text(cui_ctx *ui, usize bytes) {
   if (bytes < 100000)
      return vis_text(ui, "%zu B", bytes);
   return vis_text(ui, "%.1f KiB", (double)bytes / 1024.0);
}

// The region the word map shows.
static int focus_region(app_state *s, int nregions) {
   block *b = s->selected ? tracker_find(&s->t, s->selected) : NULL;
   int r;
   usize off;
   if (b && tracker_place(&s->t, b->ptr, &r, &off))
      return r;
   if (s->look >= 0 && s->look < nregions)
      return s->look;
   return tracker_end_region(&s->t);
}

// The block covering `word` of region `r`, if any.
static block *block_at(tracker *t, int region, usize word) {
   for (usize i = 0; i < t->blocks.len; i++) {
      block *b = &t->blocks.items[i];
      int r;
      usize off;
      if (tracker_place(t, b->ptr, &r, &off) && r == region && word >= off &&
          word < off + b->words)
         return b;
   }
   return NULL;
}

static usize widest_region(const region_info *info, int n) {
   usize w = ARENA_REGION_DEFAULT_SIZE_BYTES / ARENA_WORD - 3;
   for (int i = 0; i < n; i++)
      if (info[i].cap > w)
         w = info[i].cap;
   return w;
}

// --------------------------------------------------------------- colours

static cui_color block_color(cui_ctx *ui, const block *b) {
   if (b->stale)
      return cui_alpha(cui_color_of(ui, CUI_COLOR_TEXT_MUTED), 0.55f);
   return cui_color_of(ui, CUI_COLOR_SERIES((int)b->kind));
}

static const char *KIND_LABEL[KIND_COUNT] = {"arena_alloc", "arena_calloc",
                                             "arena_realloc", "list growth",
                                             "arena_sprintf"};

// --------------------------------------------------------------- canvases

typedef struct {
   app_state *s;
   int region;
   usize widest;
} region_paint;

static void paint_bar(cui_ctx *ui, cui_rect r, void *user) {
   region_paint *d = user;
   tracker *t = &d->s->t;
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
   if (d->region >= n)
      return;
   region_info g = info[d->region];
   float scale = r.w / (float)d->widest;
   cui_rect bar = {r.x, r.y, (float)g.cap * scale, r.h};
   cui_draw_rect(ui, bar, CUI_CORNERS(6), CUI_COLOR_SURFACE_MUTED);
   cui_push_clip(ui, bar);
   for (usize i = 0; i < t->blocks.len; i++) {
      const block *b = &t->blocks.items[i];
      int br;
      usize off;
      if (!tracker_place(t, b->ptr, &br, &off) || br != d->region)
         continue;
      float w = (float)b->words * scale - 1;
      cui_rect box = {r.x + (float)off * scale, r.y, w < 2 ? 2 : w, r.h};
      if (b->id == d->s->selected)
         cui_draw_rect_border(ui, box, CUI_CORNERS(3), block_color(ui, b),
                              CUI_COLOR_FOREGROUND, 2);
      else
         cui_draw_rect(ui, box, CUI_CORNERS(3), block_color(ui, b));
   }
   for (int i = 0; i < t->ntemps; i++) {
      int mr;
      usize len;
      if (tracker_mark(t, i, &mr, &len) && mr == d->region)
         cui_draw_rect(ui,
                       (cui_rect){r.x + (float)len * scale - 1, r.y, 2, r.h},
                       CUI_CORNERS(1), CUI_COLOR_WARNING);
   }
   cui_pop_clip(ui);
}

enum { COLS = 32, CELL = 13, CELL_GAP = 2, HEADER_WORDS = 3 };

static void paint_words(cui_ctx *ui, cui_rect r, void *user) {
   region_paint *d = user;
   tracker *t = &d->s->t;
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
   if (d->region >= n)
      return;
   region_info g = info[d->region];
   usize total = g.cap + HEADER_WORDS;
   usize mark_at[TRACKER_MAX_TEMPS];
   int nmarks = 0;
   for (int i = 0; i < t->ntemps; i++) {
      int mr;
      usize len;
      if (tracker_mark(t, i, &mr, &len) && mr == d->region)
         mark_at[nmarks++] = len;
   }
   cui_color header = cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.35f);
   for (usize c = 0; c < total; c++) {
      cui_rect cell = {r.x + (float)(c % COLS) * (CELL + CELL_GAP),
                       r.y + (float)(c / COLS) * (CELL + CELL_GAP), CELL, CELL};
      if (c < HEADER_WORDS) {
         cui_draw_rect(ui, cell, CUI_CORNERS(3), header);
         continue;
      }
      usize w = c - HEADER_WORDS;
      block *b = block_at(t, d->region, w);
      if (b && b->id == d->s->selected)
         cui_draw_rect_border(ui, cell, CUI_CORNERS(3), block_color(ui, b),
                              CUI_COLOR_FOREGROUND, 2);
      else if (b)
         cui_draw_rect(ui, cell, CUI_CORNERS(3), block_color(ui, b));
      else
         cui_draw_rect(ui, cell, CUI_CORNERS(3), CUI_COLOR_SURFACE_MUTED);
      for (int m = 0; m < nmarks; m++)
         if (mark_at[m] == w)
            cui_draw_rect(ui, (cui_rect){cell.x - 2, cell.y, 2, CELL},
                          CUI_CORNERS(1), CUI_COLOR_WARNING);
   }
}

static const char *block_tip(cui_ctx *ui, const block *b) {
   return vis_text(ui, "p%llu: %zu B asked, %zu B taken%s",
                   (unsigned long long)b->id, b->bytes, b->words * ARENA_WORD,
                   b->stale ? ", stale" : "");
}

// --------------------------------------------------------------- panels

static void stats_strip(cui_ctx *ui, app_state *s) {
   tracker_stats st = tracker_stats_of(&s->t);
   cui_box(ui, .dir = CUI_GRID, .columns = 8, .min_column_width = 120,
           .gap = 12) {
      cui_metric(ui, "Regions", vis_text(ui, "%zu", st.regions),
                 .width = CUI_FILL);
      cui_metric(ui, "Malloc'd", size_text(ui, st.reserved), .width = CUI_FILL);
      cui_metric(ui, "Bumped", size_text(ui, st.used), .width = CUI_FILL);
      cui_metric(ui, "Live, as asked", size_text(ui, st.live),
                 .width = CUI_FILL);
      cui_metric(ui, "Word padding", size_text(ui, st.padding),
                 .width = CUI_FILL);
      cui_metric(ui, "Stale copies", size_text(ui, st.stale),
                 .width = CUI_FILL);
      cui_metric(ui, "Stranded tails", size_text(ui, st.stranded),
                 .width = CUI_FILL);
      cui_metric(ui, "Free at end", size_text(ui, st.free), .width = CUI_FILL);
   }
}

static void legend(cui_ctx *ui) {
   cui_row(ui, .gap = 14, .wrap = true) {
      for (int k = 0; k < KIND_COUNT; k++) {
         cui_push_id_int(ui, k);
         cui_row(ui, .gap = 6) {
            cui_box(ui, .width = CUI_PX(10), .height = CUI_PX(10), .radius = 3,
                    .bg = CUI_COLOR_SERIES(k)) {
            }
            cui_text(ui, KIND_LABEL[k], .size = 12,
                     .color = CUI_COLOR_TEXT_SECONDARY);
         }
         cui_pop_id(ui);
      }
      cui_row(ui, .gap = 6) {
         cui_box(ui, .width = CUI_PX(10), .height = CUI_PX(10), .radius = 3,
                 .bg = CUI_COLOR_TEXT_MUTED) {
         }
         cui_text(ui, "stale", .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
      }
      cui_row(ui, .gap = 6) {
         cui_box(ui, .width = CUI_PX(2), .height = CUI_PX(12), .radius = 1,
                 .bg = CUI_COLOR_WARNING) {
         }
         cui_text(ui, "temp mark", .size = 12,
                  .color = CUI_COLOR_TEXT_SECONDARY);
      }
   }
}

static void region_cards(cui_ctx *ui, app_state *s) {
   tracker *t = &s->t;
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(t, info, TRACKER_MAX_REGIONS);
   if (n == 0) {
      cui_empty_state(ui, "No regions yet",
                      .description = "arena a = {0}; start and end are NULL "
                                     "until the first allocation mallocs a "
                                     "region.");
      return;
   }
   int end = tracker_end_region(t);
   int focus = focus_region(s, n);
   usize widest = widest_region(info, n);
   usize default_cap = ARENA_REGION_DEFAULT_SIZE_BYTES / ARENA_WORD - 3;
   for (int i = 0; i < n; i++) {
      region_info g = info[i];
      cui_push_id_int(ui, i);
      bool card = cui_card_begin(ui, &(cui_card_opts){.hoverable = true,
                                                      .selected = i == focus,
                                                      .gap = 10,
                                                      .pad = 16});
      cui_row(ui, .gap = 8) {
         cui_text(ui, vis_text(ui, "Region %d", i), .font = CUI_FONT_MEDIUM);
         cui_text(ui, vis_text(ui, "%p", g.addr), .font = CUI_FONT_MONO,
                  .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
         if (i == 0)
            cui_badge(ui, "start", .tone = CUI_TONE_NEUTRAL);
         if (i == end)
            cui_badge(ui, "end", .tone = CUI_TONE_ACCENT);
         if (g.cap > default_cap)
            cui_badge(ui, "oversized", .tone = CUI_TONE_INFO);
         if (i < end && g.len < g.cap)
            cui_badge(ui, "tail stranded", .tone = CUI_TONE_WARNING);
         cui_spacer(ui);
         cui_text(ui,
                  vis_text(ui, "%zu / %zu B used  ·  malloc %zu B",
                           g.len * ARENA_WORD, g.cap * ARENA_WORD,
                           (usize)((const u8 *)g.data - (const u8 *)g.addr) +
                               g.cap * ARENA_WORD),
                  .size = 12, .tabular = true,
                  .color = CUI_COLOR_TEXT_SECONDARY);
      }
      region_paint d = {s, i, widest};
      cui_canvas_result c =
          cui_canvas(ui, "bar", CUI_FILL, CUI_PX(36), paint_bar, &d, sizeof d);
      block *hit = NULL;
      if ((c.hovered || c.clicked) && c.rect.w > 0) {
         float scale = c.rect.w / (float)widest;
         hit = block_at(t, i, (usize)(c.mouse.x / scale));
         if (hit)
            cui_tooltip(ui, block_tip(ui, hit));
      }
      cui_card_end(ui);
      if (c.clicked && hit) {
         s->selected = hit->id;
      } else if (card || c.clicked) {
         s->selected = 0;
         s->look = i;
      }
      cui_pop_id(ui);
   }
}

static void word_map(cui_ctx *ui, app_state *s) {
   region_info info[TRACKER_MAX_REGIONS];
   int n = tracker_regions(&s->t, info, TRACKER_MAX_REGIONS);
   int r = focus_region(s, n);
   if (r < 0)
      return;
   usize total = info[r].cap + HEADER_WORDS;
   usize rows = (total + COLS - 1) / COLS;
   cui_card(ui, .gap = 10, .pad = 16) {
      cui_text(ui, vis_text(ui, "Region %d, word by word", r),
               .font = CUI_FONT_MEDIUM);
      cui_text(ui,
               "The first 3 squares are the header (next, len, cap). Each "
               "square after them is one 8-byte word of data.",
               .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
      region_paint d = {s, r, 0};
      cui_canvas_result c =
          cui_canvas(ui, "words", CUI_PX(COLS * (CELL + CELL_GAP) - CELL_GAP),
                     CUI_PX((float)rows * (CELL + CELL_GAP) - CELL_GAP),
                     paint_words, &d, sizeof d);
      if (c.hovered || c.clicked) {
         int col = (int)(c.mouse.x / (CELL + CELL_GAP));
         int row = (int)(c.mouse.y / (CELL + CELL_GAP));
         usize cell = (usize)row * COLS + (usize)col;
         block *hit = cell >= HEADER_WORDS && col < COLS
                          ? block_at(&s->t, r, cell - HEADER_WORDS)
                          : NULL;
         if (hit) {
            cui_tooltip(ui, block_tip(ui, hit));
            if (c.clicked)
               s->selected = hit->id;
         }
      }
   }
}

static void controls(cui_ctx *ui, app_state *s) {
   cui_card(ui, .gap = 12, .pad = 16) {
      cui_label(ui, "Allocate");
      cui_box(ui, .dir = CUI_GRID, .columns = 2, .gap = 8) {
         if (cui_button(ui, "arena_alloc 24 B", .full_width = true))
            run_op(s, OP_ALLOC, 24);
         if (cui_button(ui, "arena_alloc 200 B", .full_width = true))
            run_op(s, OP_ALLOC, 200);
         if (cui_button(ui, "arena_alloc 1 KiB", .full_width = true))
            run_op(s, OP_ALLOC, 1024);
         if (cui_button(ui, "arena_alloc 6 KiB", .full_width = true))
            run_op(s, OP_ALLOC, 6144);
         if (cui_button(ui, "arena_array 64 B", .full_width = true))
            run_op(s, OP_CALLOC, 64);
         if (cui_button(ui, "arena_sprintf", .full_width = true))
            run_op(s, OP_SPRINTF, 0);
      }
      cui_label(ui, "Grow");
      cui_box(ui, .dir = CUI_GRID, .columns = 3, .gap = 8) {
         if (cui_button(ui, "Realloc x2", .full_width = true,
                        .tooltip = "arena_realloc the selected block to "
                                   "twice its size"))
            run_op(s, OP_GROW, 0);
         if (cui_button(ui, "Push 1", .full_width = true,
                        .tooltip = "u64_list_push into a LIST in the arena"))
            run_op(s, OP_PUSH, 1);
         if (cui_button(ui, "Push 8", .full_width = true))
            run_op(s, OP_PUSH, 8);
      }
      cui_label(ui, "Scope");
      cui_box(ui, .dir = CUI_GRID, .columns = 2, .gap = 8) {
         if (cui_button(ui, "arena_temp_begin", .full_width = true))
            run_op(s, OP_TEMP_BEGIN, 0);
         if (cui_button(ui, "arena_temp_end", .full_width = true,
                        .disabled = s->t.ntemps == 0))
            run_op(s, OP_TEMP_END, 0);
         if (cui_button(ui, "arena_reset", .full_width = true))
            run_op(s, OP_RESET, 0);
         if (cui_button(ui, "arena_release", .full_width = true,
                        .variant = CUI_BUTTON_DANGER))
            run_op(s, OP_RELEASE, 0);
      }
      cui_separator(ui);
      cui_row(ui, .gap = 8) {
         cui_label(ui, "Guided tour");
         cui_spacer(ui);
         cui_text(ui, vis_text(ui, "%d / %d", s->tour, (int)ARRAY_SIZE(TOUR)),
                  .size = 12, .tabular = true,
                  .color = CUI_COLOR_TEXT_SECONDARY);
      }
      cui_text(ui, s->caption, .size = 13);
      cui_row(ui, .gap = 8) {
         bool done = s->tour >= (int)ARRAY_SIZE(TOUR);
         if (cui_button(ui, done ? "Restart tour" : "Next step",
                        .variant = CUI_BUTTON_PRIMARY,
                        .icon = done ? CUI_ICON_ROTATE_CCW : CUI_ICON_PLAY,
                        .shortcut = "N"))
            tour_next(s);
         if (cui_button(ui, "Clear everything",
                        .tooltip = "arena_release, then clear the log"))
            start_over(s);
      }
   }
}

static void inspector(cui_ctx *ui, app_state *s) {
   cui_card(ui, .gap = 6, .pad = 16) {
      cui_label(ui, "Selected block");
      block *b = s->selected ? tracker_find(&s->t, s->selected) : NULL;
      int r;
      usize off;
      if (!b || !tracker_place(&s->t, b->ptr, &r, &off)) {
         cui_text(ui, "Click a block in a region bar or the word map.",
                  .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
      } else {
         cui_text(ui, b->call.data, .font = CUI_FONT_MONO, .size = 12,
                  .color = CUI_COLOR_SERIES((int)b->kind));
         cui_text(ui,
                  vis_text(ui, "%p  region %d + %zu B", (const void *)b->ptr, r,
                           off * ARENA_WORD),
                  .font = CUI_FONT_MONO, .size = 12);
         cui_text(ui,
                  vis_text(ui,
                           "asked %zu B, took %zu words = %zu B (+%zu B "
                           "padding)",
                           b->bytes, b->words, b->words * ARENA_WORD,
                           b->words * ARENA_WORD - b->bytes),
                  .size = 12);
         if (b->stale)
            cui_badge(ui, "stale: copied away by arena_realloc",
                      .tone = CUI_TONE_WARNING);
         else
            cui_badge(ui, "live", .tone = CUI_TONE_SUCCESS);
         // The block's real bytes, read straight from the arena.
         usize n = b->words * ARENA_WORD < 32 ? b->words * ARENA_WORD : 32;
         for (usize row = 0; row < n; row += 8) {
            char hex[64] = {0}, ascii[20] = {0};
            int at = 0;
            for (usize i = row; i < row + 8 && i < n; i++) {
               u8 c = b->ptr[i];
               at += snprintf(hex + at, sizeof hex - (usize)at, "%02x", c);
               ascii[i - row] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            cui_push_id_int(ui, (int)row);
            cui_text(ui, vis_text(ui, "+%02zu  %-16s  %s", row, hex, ascii),
                     .font = CUI_FONT_MONO, .size = 11,
                     .color = CUI_COLOR_TEXT_SECONDARY);
            cui_pop_id(ui);
         }
      }
   }
}

static void call_log(cui_ctx *ui, app_state *s) {
   cui_card(ui, .gap = 8, .pad = 16, .height = CUI_PX(320)) {
      cui_label(ui, "C calls, newest first");
      cui_scroll(ui, .id = "log", .gap = 4) {
         usize n = s->t.log.len;
         usize shown = n < 80 ? n : 80;
         for (usize j = 0; j < shown; j++) {
            string line = s->t.log.items[n - 1 - j];
            cui_push_id_int(ui, (int)(n - j));
            cui_text(ui, line.data, .font = CUI_FONT_MONO, .size = 11,
                     .color = j == 0 ? CUI_COLOR_FOREGROUND
                                     : CUI_COLOR_TEXT_SECONDARY);
            cui_pop_id(ui);
         }
         if (n == 0)
            cui_text(ui, "arena a = {0};", .font = CUI_FONT_MONO, .size = 11,
                     .color = CUI_COLOR_TEXT_SECONDARY);
      }
   }
}

static void frame(cui_ctx *ui, void *user) {
   app_state *s = user;
   if (!cui_wants_keyboard(ui) && (cui_shortcut(ui, 0, CUI_KEY_N)))
      tour_next(s);
   cui_column(ui, .pad = 24, .gap = 16, .width = CUI_FILL, .height = CUI_FILL) {
      vis_header(ui, "Arena",
                 "base.h  ·  4096-byte regions  ·  8-byte words  "
                 "·  bump allocation");
      stats_strip(ui, s);
      cui_row(ui, .gap = 24, .width = CUI_FILL, .height = CUI_FILL,
              .align = CUI_ALIGN_STRETCH) {
         cui_scroll(ui, .id = "memory", .width = CUI_FILL, .gap = 12) {
            legend(ui);
            region_cards(ui, s);
            word_map(ui, s);
         }
         cui_scroll(ui, .id = "side", .width = CUI_PX(400), .gap = 16) {
            controls(ui, s);
            inspector(ui, s);
            call_log(ui, s);
         }
      }
   }
}

int main(void) {
   tracker_init(&app.t);
   start_over(&app);
   for (int i = vis_env_int("ARENAVIS_TOUR");
        i > 0 && app.tour < (int)ARRAY_SIZE(TOUR); i--)
      tour_next(&app);
   int rc = vis_run("Arenavis", frame, &app);
   tracker_free(&app.t);
   return rc;
}
