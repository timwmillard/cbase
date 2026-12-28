// stringvis: a window onto base.h's `string`.
//
// A string is { data, len }: 16 bytes that say where some text is, without
// owning it. stringvis runs one string function and draws every string
// struct involved as a card, with an arrow from its data field to the byte
// it points at. The bytes are drawn where they really live: the app's own
// input buffer, a string literal in read-only data, an argument buffer, or
// the arena, block by block in allocation order. Which lane an arrow lands
// in is found by comparing addresses, so the picture is what base.h did.
#include "ops.h"
#include "vis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
   const char *name;
   const char *text;
   usize len; // sizeof - 1, as S() measures it: embedded NULs count
} example;

#define EXAMPLE(name, lit) {name, lit, sizeof(lit) - 1}

static const example EXAMPLES[] = {
    EXAMPLE("HTTP request line", "  GET /index.html?lang=en HTTP/1.1  "),
    EXAMPLE("Cities in UTF-8", "Brno Kraków Ljubljana Tallinn Zürich"),
    EXAMPLE("CSV row", "4711,Ines Duarte,,Porto,2024-03-18"),
    EXAMPLE("Number with spaces", " -1250 "),
    EXAMPLE("Broken UTF-8", "caf\xc3 au lait \xff ok"),
    EXAMPLE("Embedded NUL", "LANG=en_AU.UTF-8\0HOME=/home/ines"),
};

// What input[] held before: an earlier, longer request. Decoding the text
// field overwrites only the front, so reading past the terminator finds
// the rest.
static const char LEFTOVER[] = "GET /account/settings?tab=billing HTTP/1.1\r\n"
                               "Cookie: session=7f3a9c21e4b8; user=ines\r\n";

// How the source string is made, and so where its bytes are.
typedef enum {
   HOME_VIEW,
   HOME_VIEW_BYTES,
   HOME_ARENA,
   HOME_LITERAL,
   HOME_COUNT
} source_home;

static const char *const HOME_NAME[HOME_COUNT] = {
    "string_view",
    "string_view_bytes",
    "string_from",
    "S(literal)",
};

enum { MAX_STEPS = 6 };

// How far string_view_bytes may read into input[]: past the terminator.
enum { VIEW_MAX = 128 };

// One function in the chain, with its own arguments.
typedef struct {
   op_kind op;
   int uid; // its id scope, so removing a step keeps the others' fields
   char text[128];
   char text2[128];
   float n, n2;
} step;

// A step as run this frame: its input, and what it returned.
typedef struct {
   string in;
   string in_name;
   op_result r;
} step_run;

typedef struct {
   char source[256];  // the text field, escapes such as \0 spelled out
   char input[256];   // the buffer s is made from: source, escapes decoded
   char literal[256]; // S(literal): the decoded text, as the compiler stores it
   usize literal_len;
   usize input_len; // bytes decoded into input, embedded NULs included
   int example;
   int home;     // source_home
   bool escapes; // read the text field as a C string literal: \n, \0, ...
   float view_n; // string_view_bytes length
   step steps[MAX_STEPS];
   int nsteps, next_uid;
   int pending_remove; // applied next frame, after this one has painted
   bool pending_clear;
   bool after_reset; // show what arena_reset(&a) would leave dangling
   float split;      // share of the height above the memory map
   int start_scroll; // STRINGVIS_SCROLL: open scrolled down, for screenshots
   arena data;       // what the string functions allocate, and nothing else
   arena scratch;    // labels and lists for this frame
} app_state;

static app_state app;

// Whether another step can follow: only after one that returns a string.
static bool chain_open(const app_state *s) {
   return s->nsteps == 0 || OP_INFO[s->steps[s->nsteps - 1].op].chain;
}

static bool can_add(const app_state *s) {
   return s->nsteps < MAX_STEPS && chain_open(s);
}

static void add_step(app_state *s, op_kind op) {
   if (!can_add(s))
      return;
   const op_info *info = &OP_INFO[op];
   step *st = &s->steps[s->nsteps++];
   *st = (step){.op = op,
                .uid = s->next_uid++,
                .n = (float)info->n_default,
                .n2 = (float)info->n2_default};
   snprintf(st->text, sizeof st->text, "%s",
            info->text_default ? info->text_default : "");
   snprintf(st->text2, sizeof st->text2, "%s",
            info->text2_default ? info->text2_default : "");
}

static void remove_step(app_state *s, int i) {
   if (i < 0 || i >= s->nsteps)
      return;
   memmove(&s->steps[i], &s->steps[i + 1],
           (usize)(s->nsteps - i - 1) * sizeof s->steps[0]);
   s->nsteps--;
}

static bool hex_digit(char c, int *v) {
   if (c >= '0' && c <= '9')
      *v = c - '0';
   else if (c >= 'a' && c <= 'f')
      *v = c - 'a' + 10;
   else if (c >= 'A' && c <= 'F')
      *v = c - 'A' + 10;
   else
      return false;
   return true;
}

// Spells bytes out for the text field. NUL, control bytes, backslashes and
// bytes that are not valid UTF-8 become escapes; valid UTF-8 stays as is.
static void encode_escapes(char *out, usize cap, string bytes) {
   usize o = 0;
   for (usize i = 0; i < bytes.len && o + 5 < cap;) {
      rune r;
      usize n = string_utf8_decode((string){bytes.data + i, bytes.len - i}, &r);
      u8 c = (u8)bytes.data[i];
      if (r == RUNE_INVALID || c < 32 || c == 127) {
         const char *esc = c == 0      ? "\\0"
                           : c == '\n' ? "\\n"
                           : c == '\t' ? "\\t"
                                       : NULL;
         o += (usize)(esc ? snprintf(out + o, cap - o, "%s", esc)
                          : snprintf(out + o, cap - o, "\\x%02x", c));
         i++;
      } else if (c == '\\') {
         out[o++] = '\\';
         out[o++] = '\\';
         i++;
      } else {
         for (usize k = 0; k < n && o + 1 < cap; k++)
            out[o++] = bytes.data[i++];
      }
   }
   out[o] = 0;
}

// Copies text into out, then a NUL, and returns the bytes written before it.
// With escapes on, text reads like the inside of a C string literal. The
// rest of out keeps whatever it held before, as a reused buffer would.
static usize decode_text(const char *t, bool escapes, char *out, usize cap) {
   usize o = 0;
   while (*t && o + 1 < cap) {
      char c = *t;
      usize used = 1;
      int hi, lo;
      if (escapes && t[0] == '\\') {
         used = 2;
         switch (t[1]) {
         case '0':
            c = 0;
            break;
         case 'n':
            c = '\n';
            break;
         case 'r':
            c = '\r';
            break;
         case 't':
            c = '\t';
            break;
         case '"':
            c = '"';
            break;
         case '\\':
            c = '\\';
            break;
         case 'x':
            if (hex_digit(t[2], &hi) && hex_digit(t[3], &lo)) {
               c = (char)(hi * 16 + lo);
               used = 4;
               break;
            }
            used = 1; // not an escape: keep the backslash
            break;
         default:
            used = 1;
            break;
         }
      }
      out[o++] = c;
      t += used;
   }
   out[o] = 0;
   return o;
}

// The text field decoded into the buffer the source is made from. A literal
// gets its own buffer, standing in for the program's read-only data, and is
// always read the way the compiler reads one.
static void decode_source(app_state *s) {
   if (s->home == HOME_LITERAL)
      s->literal_len =
          decode_text(s->source, true, s->literal, sizeof s->literal);
   else
      s->input_len =
          decode_text(s->source, s->escapes, s->input, sizeof s->input);
}

// Whether some byte of x can only be typed as an escape: a NUL, a control
// byte, or a byte that is not valid UTF-8.
static bool needs_escapes(string x) {
   for (usize i = 0; i < x.len;) {
      rune r;
      usize n = string_utf8_decode((string){x.data + i, x.len - i}, &r);
      u8 c = (u8)x.data[i];
      if (r == RUNE_INVALID || c < 32 || c == 127)
         return true;
      i += n;
   }
   return false;
}

static void load_example(app_state *s, int i) {
   string text = {EXAMPLES[i].text, EXAMPLES[i].len};
   s->example = i;
   if (needs_escapes(text))
      s->escapes = true;
   if (s->escapes || s->home == HOME_LITERAL)
      encode_escapes(s->source, sizeof s->source, text);
   else
      snprintf(s->source, sizeof s->source, "%.*s", (int)text.len, text.data);
   decode_source(s);
   s->view_n = (float)s->input_len;
}

// ------------------------------------------------------------ the memory map

enum {
   CARD_W = 236,
   CARD_H = 62,
   CARD_GAP = 10,
   LANES_X = CARD_W + 88,
   COLS = 20,
   CELL_W = 26,
   CELL_H = 30,
   CELL_GAP = 2,
   INDEX_H = 13,
   BAR_H = 7,
   RUNE_H = 16,
   ROW_GAP = 8,
   TITLE_H = 52,
   CARD_DY = 7, // a card sits by its lane, its data field level with the bytes
   LANE_GAP = 16,
   MAX_LANES = 8,
   MAX_CARDS = 14,
   MAX_BARS = 8,
   MAP_W = LANES_X + COLS * (CELL_W + CELL_GAP) - CELL_GAP,
};

typedef enum { LANE_INPUT, LANE_LITERAL, LANE_ARG, LANE_ARENA } lane_kind;

// A run of bytes that live together: one buffer, or one stretch of arena.
typedef struct {
   lane_kind kind;
   const u8 *base;
   usize len;
   const char *title;
   const char *note;
   const char *name; // for "-> name[i]"
   usize term;       // where the C terminator is: bytes from here are past it
   float y;
   int rows, bars;
   bool runes;
} lane;

// A string struct, as a card on the left.
typedef struct {
   string label;
   string str;
   int lane; // -1: NULL, or nowhere in the map
   usize off;
   int bar;
   const u8 *self; // where the struct itself is stored, if that is in the map
   const char *where;
   const char *kind;
   bool dangling;
   float y; // the card's top
} pointer;

typedef struct {
   int lane;
   usize off, len;
   string label;
   int bar;
   string in_name; // the step input the mark is in
   usize rel;      // offset within that input
} mark;

// An allocation in the data arena.
typedef struct {
   int lane;
   usize off;
   buffer b;
   bool copy_of_s;
} block;

typedef struct {
   lane lanes[MAX_LANES];
   int nlanes;
   pointer *ptrs;
   int nptrs, shown;
   mark *marks;
   int nmarks;
   block *blocks;
   int nblocks;
   const rune_cell *runes;
   usize nrunes;
   int rune_lane; // the runes are of a step input in this lane
   usize rune_off;
   float height;
   float more_y; // below the last card
   int hot;      // the hovered string, or -1
   bool after_reset;
   int dangling;
} mem_map;

static float row_height(const lane *l) {
   return CELL_H + INDEX_H + (float)l->bars * BAR_H + (l->runes ? RUNE_H : 0) +
          ROW_GAP;
}

static float lane_height(const lane *l) {
   return TITLE_H + (float)l->rows * row_height(l) + LANE_GAP;
}

static cui_rect cell_at(cui_rect r, const lane *l, usize i) {
   return (cui_rect){
       r.x + LANES_X + (float)(i % COLS) * (CELL_W + CELL_GAP),
       r.y + l->y + TITLE_H + (float)(i / COLS) * row_height(l),
       CELL_W,
       CELL_H,
   };
}

static cui_rect card_at(cui_rect r, const mem_map *m, int i) {
   return (cui_rect){r.x, r.y + m->ptrs[i].y, CARD_W, CARD_H};
}

static int lane_of(const mem_map *m, const void *p, usize len) {
   const u8 *b = p;
   if (!b)
      return -1;
   for (int i = 0; i < m->nlanes; i++) {
      const lane *l = &m->lanes[i];
      if (b >= l->base && b + len <= l->base + l->len)
         return i;
   }
   return -1;
}

static int add_lane(mem_map *m, lane l) {
   if (m->nlanes == MAX_LANES)
      return -1;
   m->lanes[m->nlanes] = l;
   return m->nlanes++;
}

// Gives every bar in a lane its own row where bars overlap.
static int stack_bar(usize *ends, int *nbars, usize off, usize len) {
   usize stop = off + (len ? len : 1);
   int b = 0;
   while (b < *nbars && ends[b] > off)
      b++;
   if (b == MAX_BARS)
      b = MAX_BARS - 1;
   if (b == *nbars)
      (*nbars)++;
   ends[b] = stop;
   return b;
}

static void sort_blocks(block *bs, int n) {
   for (int i = 1; i < n; i++)
      for (int j = i; j > 0 && bs[j].b.data < bs[j - 1].b.data; j--) {
         block t = bs[j];
         bs[j] = bs[j - 1];
         bs[j - 1] = t;
      }
}

static void add_arena_lanes(mem_map *m, arena *a) {
   int runs = 0;
   const u8 *run_end = NULL;
   int cur = -1;
   for (int i = 0; i < m->nblocks; i++) {
      block *bk = &m->blocks[i];
      const u8 *start = bk->b.data;
      const u8 *end = start + bk->b.len + bk->b.extra;
      // Allocations are bump-allocated: a gap of more than a few words means
      // the arena moved on to another region.
      if (cur < 0 || start < run_end || start - run_end > 64) {
         cur = add_lane(m, (lane){
                               .kind = LANE_ARENA,
                               .base = start,
                               .name = "arena",
                               .title = stringf(a, "arena a%s  ·  %p",
                                                runs ? ", another region" : "",
                                                (const void *)start)
                                            .data,
                               .note = "Bump allocated in call order. Empty "
                                       "cells between blocks are padding to "
                                       "8-byte words.",
                           });
         if (cur < 0)
            return;
         runs++;
      }
      lane *l = &m->lanes[cur];
      bk->lane = cur;
      bk->off = (usize)(start - l->base);
      if ((usize)(end - l->base) > l->len)
         l->len = (usize)(end - l->base);
      run_end = end;
   }
   if (runs == 0)
      add_lane(m, (lane){.kind = LANE_ARENA,
                         .name = "arena",
                         .title = "arena a  ·  nothing allocated",
                         .note = "This call copied nothing: every string "
                                 "below is a view of bytes someone else "
                                 "owns."});
}

static const char *pointer_kind(const mem_map *m, const pointer *p) {
   if (p->lane < 0)
      return p->str.data ? "elsewhere" : "NULL";
   const lane *l = &m->lanes[p->lane];
   if (l->kind != LANE_ARENA)
      return "view";
   if (p->dangling)
      return "dangling";
   for (int i = 0; i < m->nblocks; i++)
      if ((const char *)m->blocks[i].b.data == p->str.data &&
          m->blocks[i].b.len == p->str.len && !m->blocks[i].b.structs)
         return "arena block";
   return "view";
}

static mem_map *build_map(arena *a, app_state *s, string src,
                          const step_run *runs, int nruns) {
   mem_map *m = arena_new(a, mem_map);
   m->hot = -1;
   m->after_reset = s->after_reset;

   // Blocks in the data arena, in address order.
   usize nbuf = 1, nvals = 1, nspans = 0;
   for (int i = 0; i < nruns; i++) {
      nbuf += runs[i].r.buffers.len;
      nvals += runs[i].r.values.len;
      nspans += runs[i].r.spans.len;
   }
   m->blocks = arena_array(a, block, nbuf);
   if (s->home == HOME_ARENA)
      m->blocks[m->nblocks++] =
          (block){.b = {.data = (const u8 *)src.data,
                        .len = src.len,
                        .extra = 1,
                        .label = S("string_from: copy of input + NUL")},
                  .copy_of_s = true};
   for (int i = 0; i < nruns; i++)
      for (usize k = 0; k < runs[i].r.buffers.len; k++)
         m->blocks[m->nblocks++] = (block){.b = runs[i].r.buffers.items[k]};
   sort_blocks(m->blocks, m->nblocks);

   // Where s came from.
   if (s->home == HOME_VIEW || s->home == HOME_VIEW_BYTES)
      add_lane(
          m, (lane){.kind = LANE_INPUT,
                    .base = (const u8 *)s->input,
                    .len = src.len > s->input_len ? src.len : s->input_len + 1,
                    .term = s->input_len,
                    .name = "input",
                    .title = stringf(a, "char input[256]  ·  %p",
                                     (const void *)s->input)
                                 .data,
                    .note = s->home == HOME_VIEW
                                ? "The app's own buffer. string_view "
                                  "borrows it up to the first NUL: "
                                  "nothing is copied."
                                : "string_view_bytes trusts len: NULs do "
                                  "not stop it, and past the terminator "
                                  "is old data."});
   else if (s->home == HOME_LITERAL)
      add_lane(m, (lane){.kind = LANE_LITERAL,
                         .base = (const u8 *)src.data,
                         .len = src.len + 1,
                         .term = src.len,
                         .name = "literal",
                         .title = stringf(a, "string literal  ·  %p",
                                          (const void *)src.data)
                                      .data,
                         .note = "Read-only data in the program image. S() "
                                 "points straight at it; it lives as long "
                                 "as the program."});

   // Argument buffers, only when a string points into them.
   for (int i = 0; i < nruns; i++) {
      const step *st = &s->steps[i];
      const char *bufs[2] = {st->text, st->text2};
      const char *labels[2] = {OP_INFO[st->op].text_label,
                               OP_INFO[st->op].text2_label};
      for (int k = 0; k < 2; k++) {
         if (!labels[k])
            continue;
         usize n = strlen(bufs[k]);
         bool used = false;
         for (usize v = 0; v < runs[i].r.values.len; v++) {
            const char *d = runs[i].r.values.items[v].str.data;
            used |= d >= bufs[k] && d <= bufs[k] + n;
         }
         if (used)
            add_lane(m, (lane){.kind = LANE_ARG,
                               .base = (const u8 *)bufs[k],
                               .len = n + 1,
                               .term = n,
                               .name = k ? "text2" : "text",
                               .title = stringf(a,
                                                "step %d %s  ·  char "
                                                "%s[128]  ·  %p",
                                                i + 1, labels[k],
                                                k ? "text2" : "text",
                                                (const void *)bufs[k])
                                            .data,
                               .note = "An argument field, viewed with "
                                       "string_view."});
      }
   }
   add_arena_lanes(m, a);

   // Every string struct: s, then what each step returned.
   m->ptrs = arena_array(a, pointer, nvals);
   m->ptrs[m->nptrs++] = (pointer){.label = S("s"), .str = src};
   for (int i = 0; i < nruns; i++)
      for (usize k = 0; k < runs[i].r.values.len; k++)
         m->ptrs[m->nptrs++] =
             (pointer){.label = runs[i].r.values.items[k].label,
                       .str = runs[i].r.values.items[k].str};
   // string_split's items are stored in the arena: find each struct there.
   for (int i = 0; i < m->nblocks; i++) {
      buffer b = m->blocks[i].b;
      if (!b.structs)
         continue;
      const string *items = (const string *)b.data;
      for (usize k = 0; k < b.len / sizeof(string); k++)
         for (int p = 0; p < m->nptrs; p++)
            if (!m->ptrs[p].self && items[k].data == m->ptrs[p].str.data &&
                items[k].len == m->ptrs[p].str.len) {
               m->ptrs[p].self = (const u8 *)&items[k];
               break;
            }
   }
   for (int i = 0; i < m->nptrs; i++) {
      pointer *p = &m->ptrs[i];
      p->lane = lane_of(m, p->str.data, p->str.len);
      if (p->lane >= 0) {
         const lane *l = &m->lanes[p->lane];
         p->off = (usize)((const u8 *)p->str.data - l->base);
         p->where = stringf(a, "%s[%zu]", l->name, p->off).data;
         p->dangling = m->after_reset && l->kind == LANE_ARENA;
         m->dangling += p->dangling;
      } else {
         p->where = p->str.data ? "?" : "NULL";
      }
      p->kind = pointer_kind(m, p);
   }
   m->shown = m->nptrs < MAX_CARDS ? m->nptrs : MAX_CARDS;

   // Marks and runes are positions in a step's input, so they land wherever
   // that input does.
   m->marks = arena_array(a, mark, nspans + 1);
   m->rune_lane = -1;
   for (int i = 0; i < nruns; i++) {
      string in = runs[i].in;
      int li = lane_of(m, in.data, in.len);
      if (li < 0)
         continue;
      usize base = (usize)((const u8 *)in.data - m->lanes[li].base);
      const op_result *r = &runs[i].r;
      for (usize k = 0; k < r->spans.len; k++)
         m->marks[m->nmarks++] = (mark){.lane = li,
                                        .off = base + r->spans.items[k].off,
                                        .len = r->spans.items[k].len,
                                        .label = r->spans.items[k].label,
                                        .in_name = runs[i].in_name,
                                        .rel = r->spans.items[k].off};
      if (r->runes.len) {
         m->runes = r->runes.items;
         m->nrunes = r->runes.len;
         m->rune_lane = li;
         m->rune_off = base;
      }
   }

   // Bars, then layout.
   for (int li = 0; li < m->nlanes; li++) {
      lane *l = &m->lanes[li];
      usize ends[MAX_BARS] = {0};
      int nbars = 0;
      for (int i = 0; i < m->shown; i++)
         if (m->ptrs[i].lane == li)
            m->ptrs[i].bar =
                stack_bar(ends, &nbars, m->ptrs[i].off, m->ptrs[i].str.len);
      for (int i = 0; i < m->nmarks; i++)
         if (m->marks[i].lane == li)
            m->marks[i].bar =
                stack_bar(ends, &nbars, m->marks[i].off, m->marks[i].len);
      l->bars = nbars;
      l->runes = li == m->rune_lane && m->nrunes > 0;
      l->rows = (int)((l->len + COLS - 1) / COLS);
   }
   float y = 0;
   for (int li = 0; li < m->nlanes; li++) {
      m->lanes[li].y = y;
      y += lane_height(&m->lanes[li]);
   }
   // Cards in lane order, each as close to its lane as the ones above allow,
   // so arrows stay short. s stays first within its lane.
   int *order = arena_array(a, int, (usize)m->shown);
   for (int i = 0; i < m->shown; i++) {
      int lane_i = m->ptrs[i].lane < 0 ? MAX_LANES : m->ptrs[i].lane, j = i;
      for (; j > 0; j--) {
         int prev = m->ptrs[order[j - 1]].lane;
         if ((prev < 0 ? MAX_LANES : prev) <= lane_i)
            break;
         order[j] = order[j - 1];
      }
      order[j] = i;
   }
   float next = 0;
   for (int k = 0; k < m->shown; k++) {
      pointer *p = &m->ptrs[order[k]];
      float want = p->lane >= 0 ? m->lanes[p->lane].y + CARD_DY : next;
      p->y = want > next ? want : next;
      next = p->y + CARD_H + CARD_GAP;
   }
   m->more_y = next;
   float cards = next + (m->shown < m->nptrs ? 24 : 0);
   m->height = y > cards ? y : cards;
   return m;
}

// --------------------------------------------------------------- painting

static void text_at(cui_ctx *ui, float x, float y, cui_font font, float size,
                    cui_color color, const char *text) {
   cui_draw_text(ui, font, size, (cui_vec2){x, y}, color, text, -1);
}

static void centered_text(cui_ctx *ui, cui_rect r, cui_font font, float size,
                          cui_color color, const char *text, int len) {
   cui_text_metrics m = cui_measure_text(ui, font, size, text, len);
   cui_draw_text(
       ui, font, size,
       (cui_vec2){r.x + (r.w - m.width) / 2, r.y + (r.h - m.height) / 2}, color,
       text, len);
}

// What a byte looks like in its cell. `hex` is for bytes that are not text,
// such as the pointers and lengths inside string structs.
static void byte_glyph(cui_ctx *ui, cui_rect cell, u8 c, bool dim, bool hex) {
   cui_color ink = dim ? CUI_COLOR_TEXT_MUTED : CUI_COLOR_FOREGROUND;
   char buf[8];
   if (hex) {
      snprintf(buf, sizeof buf, "%02x", c);
      centered_text(ui, cell, CUI_FONT_MONO, 10, ink, buf, -1);
      return;
   }
   if (c > 32 && c < 127) {
      buf[0] = (char)c;
      centered_text(ui, cell, CUI_FONT_MONO, 15, ink, buf, 1);
      return;
   }
   if (c == ' ') {
      centered_text(ui, cell, CUI_FONT_MONO, 15, CUI_COLOR_TEXT_MUTED, "·", -1);
      return;
   }
   if (c == 0)
      snprintf(buf, sizeof buf, "\\0");
   else if (c == '\n')
      snprintf(buf, sizeof buf, "\\n");
   else
      snprintf(buf, sizeof buf, "%02x", c);
   centered_text(ui, cell, CUI_FONT_MONO, 10,
                 c >= 0x80 && !dim ? CUI_COLOR_INFO : CUI_COLOR_TEXT_MUTED, buf,
                 -1);
}

// A string's colour, dimmed while another one is hovered. Only its arrow
// turns red when it dangles, so the bars still tell the strings apart.
static cui_color pointer_color(cui_ctx *ui, const mem_map *m, int i) {
   cui_color c = cui_color_of(ui, CUI_COLOR_SERIES(i));
   return m->hot >= 0 && m->hot != i ? cui_alpha(c, 0.3f) : c;
}

static const block *block_at(const mem_map *m, int li, usize i) {
   for (int k = 0; k < m->nblocks; k++) {
      const block *b = &m->blocks[k];
      if (b->lane == li && i >= b->off && i < b->off + b->b.len + b->b.extra)
         return b;
   }
   return NULL;
}

static void paint_lane(cui_ctx *ui, cui_rect r, const mem_map *m, int li) {
   const lane *l = &m->lanes[li];
   bool freed = m->after_reset && l->kind == LANE_ARENA && l->len;
   text_at(ui, r.x + LANES_X, r.y + l->y, CUI_FONT_MEDIUM, 13,
           CUI_COLOR_FOREGROUND, l->title);
   text_at(ui, r.x + LANES_X, r.y + l->y + 18, CUI_FONT_BODY, 11,
           freed ? CUI_COLOR_DANGER : CUI_COLOR_TEXT_SECONDARY,
           freed ? "After arena_reset: these bytes belong to the next "
                   "allocation. Anything pointing here dangles."
                 : l->note);
   const pointer *hot = m->hot >= 0 ? &m->ptrs[m->hot] : NULL;
   cui_color muted = cui_color_of(ui, CUI_COLOR_SURFACE_MUTED);

   for (usize i = 0; i < l->len; i++) {
      cui_rect cell = cell_at(r, l, i);
      u8 byte = l->base[i];
      const block *bk = l->kind == LANE_ARENA ? block_at(m, li, i) : NULL;
      bool spare, past = false, dim = false;
      cui_color fill = muted;
      if (l->kind == LANE_ARENA) {
         spare = !bk || i >= bk->off + bk->b.len;
         dim = bk && bk->b.stale;
         if (bk && bk->b.structs)
            // Alternate the two fields of each struct: data, then len.
            fill = ((i - bk->off) / 8) % 2 == 0
                       ? cui_alpha(cui_color_of(ui, CUI_COLOR_INFO), 0.22f)
                       : muted;
      } else {
         spare = i == l->term; // the C terminator
         // Past the terminator: bytes no C string can reach, but a
         // string with a longer len can.
         past = i > l->term;
         if (past)
            fill = cui_alpha(cui_color_of(ui, CUI_COLOR_WARNING), 0.14f);
      }
      if (hot && hot->lane == li && i >= hot->off &&
          i < hot->off + hot->str.len && !spare)
         fill = cui_alpha(pointer_color(ui, m, m->hot), 0.35f);
      if (freed)
         fill = cui_alpha(cui_color_of(ui, CUI_COLOR_DANGER), 0.12f);
      if (!bk && l->kind == LANE_ARENA)
         cui_draw_rect_border(ui, cell, CUI_CORNERS(5), CUI_COLOR_BACKGROUND,
                              CUI_COLOR_BORDER_SUBTLE, 1);
      else if (spare)
         cui_draw_rect_border(ui, cell, CUI_CORNERS(5), CUI_COLOR_BACKGROUND,
                              CUI_COLOR_BORDER, 1);
      else
         cui_draw_rect(ui, cell, CUI_CORNERS(5), fill);
      if (bk || l->kind != LANE_ARENA)
         byte_glyph(ui, cell, byte, dim || spare || past || freed,
                    bk && bk->b.structs);
      char idx[16];
      int n = snprintf(idx, sizeof idx, "%zu", i);
      centered_text(ui, (cui_rect){cell.x, cell.y + CELL_H, CELL_W, INDEX_H},
                    CUI_FONT_BODY, 9, CUI_COLOR_TEXT_MUTED, idx, n);
   }

   // A band above each arena block marks where it starts and ends.
   for (int k = 0; k < m->nblocks; k++) {
      const block *bk = &m->blocks[k];
      if (bk->lane != li)
         continue;
      usize end = bk->off + bk->b.len + bk->b.extra;
      cui_color c = cui_color_of(ui, bk->copy_of_s ? CUI_COLOR_SERIES(0)
                                     : bk->b.stale ? CUI_COLOR_TEXT_MUTED
                                                   : CUI_COLOR_FOREGROUND);
      for (usize i = bk->off; i < end; i++) {
         cui_rect cell = cell_at(r, l, i);
         bool last = i + 1 == end || (i + 1) % COLS == 0;
         cui_draw_rect(
             ui,
             (cui_rect){cell.x, cell.y - 5, CELL_W + (last ? 0 : CELL_GAP), 2},
             CUI_CORNERS(1), cui_alpha(c, 0.6f));
      }
   }

   // Bars: one per string or mark, under the bytes it covers.
   for (int pass = 0; pass < 2; pass++) {
      int n = pass ? m->nmarks : m->shown;
      for (int k = 0; k < n; k++) {
         usize off, len;
         int bar;
         cui_color c;
         if (pass == 0) {
            const pointer *p = &m->ptrs[k];
            if (p->lane != li)
               continue;
            off = p->off, len = p->str.len, bar = p->bar;
            c = pointer_color(ui, m, k);
         } else {
            const mark *mk = &m->marks[k];
            if (mk->lane != li)
               continue;
            off = mk->off, len = mk->len, bar = mk->bar;
            c = cui_color_of(ui, CUI_COLOR_WARNING);
            if (m->hot >= 0)
               c = cui_alpha(c, 0.3f);
         }
         float dy = CELL_H + INDEX_H + (float)bar * BAR_H + 1;
         if (len == 0) {
            cui_rect at = cell_at(r, l, off);
            cui_draw_rect(ui, (cui_rect){at.x - 2, at.y - 2, 3, dy + 4},
                          CUI_CORNERS(1), c);
            continue;
         }
         for (usize i = off; i < off + len; i++) {
            cui_rect cell = cell_at(r, l, i);
            bool last = i + 1 == off + len || (i + 1) % COLS == 0;
            cui_draw_rect(ui,
                          (cui_rect){cell.x, cell.y + dy,
                                     CELL_W + (last ? 0 : CELL_GAP), BAR_H - 3},
                          CUI_CORNERS(2), c);
         }
      }
   }

   // Runes: group each codepoint's bytes and name it underneath.
   if (!l->runes)
      return;
   for (usize k = 0; k < m->nrunes; k++) {
      rune_cell rc = m->runes[k];
      cui_rect first = cell_at(r, l, m->rune_off + rc.pos);
      float y = first.y + CELL_H + INDEX_H + (float)l->bars * BAR_H;
      float w = (float)rc.size * (CELL_W + CELL_GAP) - CELL_GAP;
      bool bad = rc.r == RUNE_INVALID;
      cui_draw_rect(ui, (cui_rect){first.x, y + 1, w, 2}, CUI_CORNERS(1),
                    bad ? CUI_COLOR_DANGER : CUI_COLOR_SERIES(k % 2 ? 1 : 0));
      char label[32];
      int n = rc.size > 1 || bad
                  ? snprintf(label, sizeof label, "U+%04X", (unsigned)rc.r)
                  : 0;
      if (n)
         centered_text(
             ui, (cui_rect){first.x, y + 3, w, RUNE_H - 3}, CUI_FONT_MONO, 9,
             bad ? CUI_COLOR_DANGER : CUI_COLOR_TEXT_SECONDARY, label, n);
   }
}

static void paint_card(cui_ctx *ui, cui_rect r, const mem_map *m, int i) {
   const pointer *p = &m->ptrs[i];
   cui_rect c = card_at(r, m, i);
   bool hot = m->hot == i;
   cui_color tone = pointer_color(ui, m, i);
   cui_draw_rect_border(ui, c, CUI_CORNERS(8), CUI_COLOR_SURFACE_MUTED,
                        hot ? tone : cui_color_of(ui, CUI_COLOR_BORDER),
                        hot ? 1.5f : 1);
   cui_draw_rect(ui, (cui_rect){c.x, c.y + 10, 3, c.h - 20}, CUI_CORNERS(1),
                 tone);
   char buf[96];
   snprintf(buf, sizeof buf, "string %.*s", (int)p->label.len, p->label.data);
   text_at(ui, c.x + 12, c.y + 8, CUI_FONT_MEDIUM, 12, CUI_COLOR_FOREGROUND,
           buf);
   const char *size = p->kind;
   cui_text_metrics sm = cui_measure_text(ui, CUI_FONT_BODY, 10, size, -1);
   text_at(ui, c.x + c.w - 10 - sm.width, c.y + 10, CUI_FONT_BODY, 10,
           p->dangling ? CUI_COLOR_DANGER : CUI_COLOR_TEXT_SECONDARY, size);

   text_at(ui, c.x + 12, c.y + 27, CUI_FONT_MONO, 11, CUI_COLOR_TEXT_MUTED,
           ".data");
   snprintf(buf, sizeof buf, "%p", (const void *)p->str.data);
   text_at(ui, c.x + 56, c.y + 27, CUI_FONT_MONO, 11, CUI_COLOR_FOREGROUND,
           p->str.data ? buf : "NULL");
   text_at(ui, c.x + 12, c.y + 43, CUI_FONT_MONO, 11, CUI_COLOR_TEXT_MUTED,
           ".len");
   snprintf(buf, sizeof buf, "%zu", p->str.len);
   text_at(ui, c.x + 56, c.y + 43, CUI_FONT_MONO, 11, CUI_COLOR_FOREGROUND,
           buf);

   snprintf(buf, sizeof buf, "\xe2\x86\x92 %s", p->where);
   cui_text_metrics km = cui_measure_text(ui, CUI_FONT_BODY, 10, buf, -1);
   text_at(ui, c.x + c.w - 10 - km.width, c.y + 44, CUI_FONT_BODY, 10,
           p->dangling ? CUI_COLOR_DANGER : CUI_COLOR_TEXT_SECONDARY, buf);
}

static cui_vec2 bezier(cui_vec2 a, cui_vec2 b, cui_vec2 c, cui_vec2 d,
                       float t) {
   float u = 1 - t;
   float w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
   return (cui_vec2){w0 * a.x + w1 * b.x + w2 * c.x + w3 * d.x,
                     w0 * a.y + w1 * b.y + w2 * c.y + w3 * d.y};
}

// The data field's arrow: from the card to the first byte it points at.
static void paint_arrow(cui_ctx *ui, cui_rect r, const mem_map *m, int i) {
   const pointer *p = &m->ptrs[i];
   cui_rect c = card_at(r, m, i);
   cui_vec2 from = {c.x + c.w, c.y + 33};
   cui_color tone = pointer_color(ui, m, i);
   if (p->dangling)
      tone = cui_alpha(cui_color_of(ui, CUI_COLOR_DANGER),
                       m->hot >= 0 && m->hot != i ? 0.3f : 1.0f);
   cui_draw_circle(ui, from, 3.5f, tone);
   if (p->lane < 0) {
      text_at(ui, from.x + 10, from.y - 7, CUI_FONT_MONO, 11,
              CUI_COLOR_TEXT_MUTED, p->str.data ? "?" : "NULL");
      return;
   }
   cui_rect cell = cell_at(r, &m->lanes[p->lane], p->off);
   cui_vec2 to = {cell.x + 5, cell.y - 7};
   cui_vec2 c1 = {from.x + 56, from.y}, c2 = {to.x, to.y - 14};
   enum { STEPS = 32 };
   cui_vec2 pts[STEPS + 1];
   for (int k = 0; k <= STEPS; k++)
      pts[k] = bezier(from, c1, c2, to, (float)k / STEPS);
   float width = m->hot == i ? 2.0f : 1.4f;
   if (p->dangling) {
      for (int k = 0; k < STEPS; k += 2)
         cui_draw_line(ui, pts[k], pts[k + 1], width, tone);
      cui_draw_line(ui, (cui_vec2){to.x - 4, to.y - 4},
                    (cui_vec2){to.x + 4, to.y + 4}, 2, tone);
      cui_draw_line(ui, (cui_vec2){to.x - 4, to.y + 4},
                    (cui_vec2){to.x + 4, to.y - 4}, 2, tone);
      return;
   }
   cui_draw_polyline(ui, pts, STEPS + 1, width, tone, false);
   cui_vec2 head[3] = {
       {to.x, to.y + 3}, {to.x - 4, to.y - 5}, {to.x + 4, to.y - 5}};
   cui_draw_polygon(ui, head, 3, tone);
}

// Outlines where the hovered struct itself is stored (string_split's array).
static void paint_self(cui_ctx *ui, cui_rect r, const mem_map *m) {
   if (m->hot < 0 || !m->ptrs[m->hot].self)
      return;
   int li = lane_of(m, m->ptrs[m->hot].self, sizeof(string));
   if (li < 0)
      return;
   const lane *l = &m->lanes[li];
   usize off = (usize)(m->ptrs[m->hot].self - l->base);
   cui_color tone = pointer_color(ui, m, m->hot);
   for (usize i = off; i < off + sizeof(string); i++) {
      cui_rect cell = cell_at(r, l, i);
      cui_draw_rect_border(ui, cell, CUI_CORNERS(5), cui_alpha(tone, 0.25f),
                           tone, 1.5f);
   }
}

static void paint_map(cui_ctx *ui, cui_rect r, void *user) {
   const mem_map *m = *(mem_map **)user;
   for (int li = 0; li < m->nlanes; li++)
      paint_lane(ui, r, m, li);
   paint_self(ui, r, m);
   for (int i = 0; i < m->shown; i++)
      paint_card(ui, r, m, i);
   if (m->shown < m->nptrs) {
      char more[48];
      snprintf(more, sizeof more, "+ %d more strings", m->nptrs - m->shown);
      text_at(ui, r.x + 12, r.y + m->more_y, CUI_FONT_BODY, 12,
              CUI_COLOR_TEXT_MUTED, more);
   }
   // Arrows last, so they cross over the cells; the hovered one on top.
   for (int i = 0; i < m->shown; i++)
      if (i != m->hot)
         paint_arrow(ui, r, m, i);
   if (m->hot >= 0 && m->hot < m->shown)
      paint_arrow(ui, r, m, m->hot);
}

// What is under the pointer: a card, or a byte (then the string that best
// covers it is hot too).
static void map_hover(cui_ctx *ui, mem_map *m, cui_vec2 at) {
   if (at.x < CARD_W) {
      for (int i = 0; i < m->shown; i++)
         if (at.y >= m->ptrs[i].y && at.y < m->ptrs[i].y + CARD_H)
            m->hot = i;
      return;
   }
   for (int li = 0; li < m->nlanes; li++) {
      const lane *l = &m->lanes[li];
      float top = l->y + TITLE_H;
      if (at.y < top || at.y >= top + (float)l->rows * row_height(l) ||
          at.x < LANES_X)
         continue;
      usize col = (usize)((at.x - LANES_X) / (CELL_W + CELL_GAP));
      usize i = (usize)((at.y - top) / row_height(l)) * COLS + col;
      if (col >= COLS || i >= l->len)
         return;
      // The shortest string covering the byte is the most specific one.
      usize best = (usize)-1;
      for (int k = 0; k < m->shown; k++) {
         const pointer *p = &m->ptrs[k];
         if (p->lane == li && i >= p->off && i < p->off + p->str.len &&
             p->str.len <= best)
            m->hot = k, best = p->str.len;
      }
      u8 b = l->base[i];
      cui_tooltip(ui, vis_text(ui, "%s[%zu]  0x%02x  at %p", l->name, i, b,
                               (const void *)(l->base + i)));
      return;
   }
}

// --------------------------------------------------------------- panels

static void op_list(cui_ctx *ui, app_state *s) {
   bool open = can_add(s);
   cui_text(ui,
            !chain_open(s) ? "The chain has ended: its last step does not "
                             "return a string."
            : open         ? "Click a function to add it as the next step."
                           : "The chain is full.",
            .size = 12, .color = CUI_COLOR_TEXT_MUTED);
   // cui_nav_item honours the disabled scope but does not dim itself.
   cui_push_disabled(ui, !open);
   cui_column(ui, .gap = 2, .width = CUI_FILL, .opacity = open ? 1.0f : 0.45f) {
      for (int g = 0; g < GROUP_COUNT; g++) {
         cui_nav_section(ui, GROUP_NAME[g]);
         for (int i = 0; i < OP_COUNT; i++) {
            if (OP_INFO[i].group != (op_group)g)
               continue;
            // The group names the shared highlight. It must differ from the
            // scroll area's id: CUI keeps both states under the id.
            if (cui_nav_item(ui, OP_INFO[i].name, .group = "op highlight",
                             .badge = OP_INFO[i].chain ? NULL : "ends"))
               add_step(s, (op_kind)i);
         }
      }
   }
   cui_pop_disabled(ui);
}

static string make_source(app_state *s) {
   decode_source(s);
   switch ((source_home)s->home) {
   case HOME_VIEW_BYTES:
      return string_view_bytes(s->input, (usize)s->view_n);
   case HOME_ARENA:
      return string_from(&s->data, s->input);
   case HOME_LITERAL:
      // S() measures with sizeof - 1, so embedded NULs count.
      return (string){s->literal, s->literal_len};
   case HOME_VIEW:
   case HOME_COUNT:
      break;
   }
   return string_view(s->input);
}

static const char *home_code(cui_ctx *ui, app_state *s, string src) {
   switch ((source_home)s->home) {
   case HOME_VIEW:
      return src.len < s->input_len
                 ? "string s = string_view(input);  // strlen stops at the "
                   "first NUL"
                 : "string s = string_view(input);  // strlen, then borrow";
   case HOME_VIEW_BYTES:
      if (src.len > s->input_len)
         return vis_text(ui,
                         "string s = string_view_bytes(input, %zu);  // reads "
                         "%zu bytes past the terminator",
                         src.len, src.len - s->input_len);
      return vis_text(ui,
                      "string s = string_view_bytes(input, %zu);  // borrow "
                      "%zu bytes, NULs and all",
                      src.len, src.len);
   case HOME_ARENA:
      return vis_text(ui,
                      "string s = string_from(&a, input);  // copy %zu "
                      "bytes + NUL: strlen stops at the first NUL",
                      src.len);
   case HOME_LITERAL:
   case HOME_COUNT:
      break;
   }
   if (strlen(s->source) > 40)
      return vis_text(ui, "string s = S(\"%.36s...\");  // len %zu: sizeof - 1",
                      s->source, src.len);
   return vis_text(ui, "string s = S(\"%s\");  // len %zu: sizeof - 1%s",
                   s->source, src.len,
                   src.len > strlen(src.data) ? ", NULs and all" : "");
}

static void source_card(cui_ctx *ui, app_state *s, string src) {
   cui_card(ui, .gap = 10, .pad = 16) {
      cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
         cui_label(ui, "Source s");
         cui_spacer(ui);
         int home = s->home;
         if (cui_segmented(ui, "how s is made", HOME_NAME, HOME_COUNT, &home,
                           .size = CUI_SIZE_SM)) {
            s->home = home;
         }
      }
      cui_input(ui, "source", s->source, sizeof s->source, .width = CUI_FILL,
                .clearable = true,
                .hint = s->home == HOME_LITERAL
                            ? "What goes between the quotes of S(\"...\"), "
                              "read as the compiler reads it: \\0 \\xNN \\n "
                              "\\r \\t \\\" \\\\."
                        : s->escapes ? "As in a C literal: \\0 is a NUL byte, "
                                       "\\xNN any byte, also \\n \\r \\t \\\" "
                                       "and \\\\."
                                     : "Taken as typed: \\n is a backslash and "
                                       "an n.");
      if (s->home == HOME_LITERAL) {
         // In source code a literal always has its escapes decoded.
         bool always = true;
         cui_push_disabled(ui, true);
         cui_checkbox(ui, "Read as a C string literal", &always,
                      .description = "Always, for S(): the compiler decodes "
                                     "the escapes");
         cui_pop_disabled(ui);
      } else {
         cui_checkbox(ui, "Read as a C string literal", &s->escapes,
                      .description = "Turn escapes such as \\n and \\0 "
                                     "into the bytes they stand for");
      }
      if (s->home == HOME_VIEW_BYTES)
         cui_slider(ui, "n", &s->view_n, 0, VIEW_MAX, .step = 1,
                    .show_value = true, .width = CUI_PX(320));
      cui_text(ui, home_code(ui, s, src), .font = CUI_FONT_MONO, .size = 12,
               .color = CUI_COLOR_TEXT_SECONDARY);
      cui_row(ui, .gap = 8, .wrap = true) {
         for (int i = 0; i < (int)ARRAY_SIZE(EXAMPLES); i++)
            if (cui_button(ui, EXAMPLES[i].name, .size = CUI_SIZE_SM,
                           .selected =
                               s->example == i && src.len == EXAMPLES[i].len &&
                               !memcmp(src.data, EXAMPLES[i].text, src.len),
                           .tooltip = "Use this as the source"))
               load_example(s, i);
      }
   }
}

// One step: the function, its arguments, the call and what came back.
// Returns true when its remove button was pressed.
static bool step_card(cui_ctx *ui, step *st, int i, const step_run *run) {
   const op_info *info = &OP_INFO[st->op];
   const op_result *r = &run->r;
   bool removed = false;
   cui_push_id_int(ui, st->uid);
   cui_card(ui, .gap = 10, .pad = 16) {
      cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
         cui_badge(ui, vis_text(ui, "%d", i + 1), .tone = CUI_TONE_NEUTRAL);
         cui_text(ui, info->name, .font = CUI_FONT_MONO, .size = 14);
         cui_text(ui,
                  vis_text(ui, "on " STR_FMT "  ·  returns %s",
                           STR_ARG(run->in_name), info->returns),
                  .size = 12, .color = CUI_COLOR_TEXT_MUTED);
         cui_spacer(ui);
         if (!info->chain)
            cui_badge(ui, "ends the chain", .tone = CUI_TONE_INFO);
         removed = cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM,
                                   .tooltip = "Remove this step");
      }
      if (info->text_label || info->n_label) {
         usize len = run->in.len;
         float hi =
             st->op == OP_BUILDER || st->op == OP_UTF8_PREFIX ? 20 : (float)len;
         float lo = info->n_signed ? -(float)len : 0;
         cui_row(ui, .gap = 16, .wrap = true, .align = CUI_ALIGN_END) {
            if (info->text_label)
               cui_input(ui, "text", st->text, sizeof st->text,
                         .label = info->text_label, .width = CUI_PX(220));
            if (info->text2_label)
               cui_input(ui, "text2", st->text2, sizeof st->text2,
                         .label = info->text2_label, .width = CUI_PX(220));
            if (info->n_label)
               cui_slider(ui, info->n_label, &st->n, lo, hi, .step = 1,
                          .show_value = true, .width = CUI_PX(220));
            if (info->n2_label)
               cui_slider(ui, info->n2_label, &st->n2, lo, hi, .step = 1,
                          .show_value = true, .width = CUI_PX(220));
         }
      }
      cui_text(ui, r->call.data, .font = CUI_FONT_MONO, .size = 13);
      cui_row(ui, .gap = 8) {
         cui_text(ui, "returns", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
         cui_text(ui, r->value.data, .font = CUI_FONT_MONO, .size = 13,
                  .color = r->failed ? CUI_COLOR_WARNING : CUI_COLOR_ACCENT);
      }
      cui_text(ui, r->note.data, .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
   }
   cui_pop_id(ui);
   return removed;
}

static void chain(cui_ctx *ui, app_state *s, const step_run *runs) {
   int remove = -1;
   for (int i = 0; i < s->nsteps; i++)
      if (step_card(ui, &s->steps[i], i, &runs[i]))
         remove = i;
   if (s->nsteps == 0)
      cui_text(ui,
               "Pick a function on the left to apply it to s. A function "
               "that returns a string can take another one after it.",
               .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
   else
      cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
         cui_text(
             ui,
             !chain_open(s)
                 ? vis_text(ui,
                            "%s returns %s, so nothing can follow it. "
                            "Remove it to keep chaining.",
                            OP_INFO[s->steps[s->nsteps - 1].op].name,
                            OP_INFO[s->steps[s->nsteps - 1].op].returns)
             : s->nsteps == MAX_STEPS
                 ? vis_text(ui, "The chain holds up to %d steps.", MAX_STEPS)
                 : vis_text(ui, "Next step: any function, applied to r%d.",
                            s->nsteps),
             .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
         if (cui_button(ui, "Remove last step", .size = CUI_SIZE_SM,
                        .tooltip = "Cmd+Backspace"))
            remove = s->nsteps - 1;
         if (cui_button(ui, "Clear steps", .size = CUI_SIZE_SM,
                        .variant = CUI_BUTTON_GHOST))
            s->pending_clear = true;
      }
   s->pending_remove = remove;
}

static void swatch(cui_ctx *ui, cui_color c) {
   cui_box(ui, .width = CUI_PX(10), .height = CUI_PX(10), .radius = 3,
           .bg = c) {
   }
}

static void map_legend(cui_ctx *ui, const mem_map *m) {
   if (m->nblocks) {
      cui_text(ui, "Arena blocks", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
      for (int k = 0; k < m->nblocks; k++) {
         const block *bk = &m->blocks[k];
         cui_push_id_int(ui, k);
         cui_row(ui, .gap = 8) {
            swatch(ui, bk->copy_of_s ? CUI_COLOR_SERIES(0)
                       : bk->b.stale ? CUI_COLOR_TEXT_MUTED
                                     : CUI_COLOR_FOREGROUND);
            cui_text(ui,
                     vis_text(ui, "arena[%zu..%zu)  " STR_FMT, bk->off,
                              bk->off + bk->b.len + bk->b.extra,
                              STR_ARG(bk->b.label)),
                     .font = CUI_FONT_MONO, .size = 12,
                     .color = CUI_COLOR_TEXT_SECONDARY);
            if (bk->b.stale)
               cui_badge(ui, "stale", .tone = CUI_TONE_WARNING);
         }
         cui_pop_id(ui);
      }
   }
   if (m->nmarks) {
      cui_row(ui, .gap = 14, .wrap = true) {
         for (int k = 0; k < m->nmarks; k++) {
            const mark *mk = &m->marks[k];
            cui_push_id_int(ui, k);
            cui_row(ui, .gap = 6) {
               swatch(ui, CUI_COLOR_WARNING);
               cui_text(ui,
                        vis_text(ui, STR_FMT "  " STR_FMT "[%zu, %zu)",
                                 STR_ARG(mk->label), STR_ARG(mk->in_name),
                                 mk->rel, mk->rel + mk->len),
                        .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
            }
            cui_pop_id(ui);
         }
      }
   }
}

static void memory_card(cui_ctx *ui, app_state *s, mem_map *m) {
   cui_card(ui, .gap = 12, .pad = 16) {
      cui_row(ui, .gap = 16, .width = CUI_FILL, .align = CUI_ALIGN_START) {
         cui_column(ui, .gap = 4, .width = CUI_FILL) {
            cui_label(ui, "Memory");
            cui_text(ui,
                     "Each card is a string struct: a pointer and a length, "
                     "16 bytes. The arrow is its data pointer. Hover a card "
                     "or a byte to trace it.",
                     .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
         }
         cui_switch(ui, "After arena_reset(&a)", &s->after_reset,
                    .description = "Mark what would dangle");
      }
      if (s->after_reset)
         cui_text(ui,
                  m->dangling
                      ? vis_text(ui,
                                 "%d of these strings would dangle: they "
                                 "keep their pointers, but the arena hands "
                                 "those bytes to the next allocation. A view "
                                 "of an arena string dangles with it.",
                                 m->dangling)
                      : "Nothing would dangle: no string here points into "
                        "the arena, so resetting it cannot hurt them.",
                  .size = 13,
                  .color = m->dangling ? CUI_COLOR_DANGER : CUI_COLOR_SUCCESS);
      cui_canvas_result c =
          cui_canvas(ui, "memory map", CUI_PX(MAP_W), CUI_PX(m->height),
                     paint_map, &m, sizeof m);
      // Painting happens after the frame, so setting hot now still shows.
      if (c.hovered)
         map_hover(ui, m, c.mouse);
      map_legend(ui, m);
   }
}

static void frame(cui_ctx *ui, void *user) {
   app_state *s = user;
   // The previous frame has been painted: its results can go, and steps
   // removed during it can be dropped.
   arena_reset(&s->data);
   arena_reset(&s->scratch);
   if (s->pending_clear)
      s->nsteps = 0;
   remove_step(s, s->pending_remove);
   s->pending_clear = false;
   s->pending_remove = -1;
   if (!cui_wants_keyboard(ui) &&
       cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_BACKSPACE))
      remove_step(s, s->nsteps - 1);

   // Run the chain: each step takes the string the one before returned.
   string src = make_source(s);
   step_run *runs = arena_array(&s->scratch, step_run, MAX_STEPS);
   string cur = src, cur_name = S("s");
   for (int i = 0; i < s->nsteps; i++) {
      step *st = &s->steps[i];
      string out_name = stringf(&s->scratch, "r%d", i + 1);
      runs[i].in = cur;
      runs[i].in_name = cur_name;
      runs[i].r = op_run(&s->data, &s->scratch, st->op,
                         (op_args){.s = cur,
                                   .text = string_view(st->text),
                                   .text2 = string_view(st->text2),
                                   .n = (isize)st->n,
                                   .n2 = (isize)st->n2,
                                   .in_name = cur_name,
                                   .out_name = out_name});
      cur = runs[i].r.out;
      cur_name = out_name;
   }
   mem_map *m = build_map(&s->scratch, s, src, runs, s->nsteps);

   cui_column(ui, .pad = 24, .gap = 16, .width = CUI_FILL, .height = CUI_FILL) {
      vis_header(ui, "Strings",
                 "base.h  ·  string = { data, len }  ·  chain functions and "
                 "watch where every result points");
      cui_row(ui, .gap = 24, .width = CUI_FILL, .height = CUI_FILL,
              .align = CUI_ALIGN_STRETCH) {
         cui_scroll(ui, .id = "op list", .width = CUI_PX(220), .gap = 2) {
            op_list(ui, s);
         }
         cui_split(ui, "chain and memory", &s->split, .vertical = true,
                   .min_first = 200, .min_second = 220, .width = CUI_FILL,
                   .height = CUI_FILL) {
            cui_scroll(ui, .id = "chain", .gap = 16) {
               source_card(ui, s, src);
               chain(ui, s, runs);
            }
            cui_split_next(ui);
            if (s->start_scroll && cui_frame_count(ui) < 3)
               cui_scroll_to(ui, "memory", (float)s->start_scroll);
            cui_scroll(ui, .id = "memory", .gap = 16) {
               memory_card(ui, s, m);
            }
         }
      }
   }
}

// STRINGVIS_STEPS=3,20 starts with string_trim then string_upper (op
// numbers, counted from 0 down the list), for screenshots.
// Adds the steps in a comma-separated list of function numbers, "3,20,0".
static void preload_steps(app_state *s, const char *list) {
   const char *v = list;
   while (v && *v) {
      char *end;
      long op = strtol(v, &end, 10);
      if (end == v)
         break;
      if (op >= 0 && op < OP_COUNT)
         add_step(s, (op_kind)op);
      v = *end == ',' ? end + 1 : end;
   }
}

// Starting state, shared with stringvis_shot. The STRINGVIS_* variables open
// the app in a given state, for screenshots.
static void app_init(app_state *s) {
   s->pending_remove = -1;
   memcpy(s->input, LEFTOVER, sizeof LEFTOVER);
   s->split = 0.5f;
   s->home = vis_env_int("STRINGVIS_HOME") % HOME_COUNT;
   load_example(s,
                vis_env_int("STRINGVIS_EXAMPLE") % (int)ARRAY_SIZE(EXAMPLES));
   s->after_reset = vis_env_int("STRINGVIS_RESET") != 0;
   s->start_scroll = vis_env_int("STRINGVIS_SCROLL");
   if (vis_env_int("STRINGVIS_N"))
      s->view_n = (float)vis_env_int("STRINGVIS_N");
   preload_steps(s, getenv("STRINGVIS_STEPS"));
}

static void app_release(app_state *s) {
   arena_release(&s->data);
   arena_release(&s->scratch);
}

// stringvis_shot includes this file for its state and frame, with its own
// main.
#ifndef STRINGVIS_NO_MAIN
int main(void) {
   app_init(&app);
   int rc = vis_run("Stringvis", frame, &app);
   app_release(&app);
   return rc;
}
#endif
