// Checks that ops reports what base.h's string functions really do: which
// results are slices of the source and which are copies in the arena.
#include "ops.h"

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

static const string REQUEST = S("  GET /index.html?lang=en HTTP/1.1  ");

static arena data, scratch;

static op_result run2(op_kind op, op_args in) {
   arena_reset(&data);
   arena_reset(&scratch);
   return op_run(&data, &scratch, op, in);
}

static op_result run(op_kind op, string s, string text, isize n) {
   return run2(op, (op_args){.s = s, .text = text, .n = n});
}

// x is a slice of s starting at byte off.
static bool slice_at(string x, string s, usize off, usize len) {
   return x.data == s.data + off && x.len == len;
}

static void test_slices_point_into_source(void) {
   op_result r = run(OP_TRIM, REQUEST, S(""), 0);
   CHECK(r.values.len == 1 && r.buffers.len == 0);
   CHECK(slice_at(r.values.items[0].str, REQUEST, 2, 32));

   r = run2(OP_SLICE, (op_args){.s = REQUEST, .n = 2, .n2 = -2});
   CHECK(r.values.len == 1);
   CHECK(slice_at(r.values.items[0].str, REQUEST, 2, REQUEST.len - 4));
}

static void test_search(void) {
   op_result r = run(OP_INDEX_OF, REQUEST, S("html"), 0);
   CHECK(!r.failed && r.spans.items[0].off == 13);
   r = run(OP_INDEX_OF, REQUEST, S("xml"), 0);
   CHECK(r.failed && r.spans.len == 0 && string_eq(r.value, S("-1")));
   string other = S("  GET /index.html?lang=fr HTTP/1.1  ");
   r = run(OP_CMP, REQUEST, other, 0);
   CHECK(r.spans.len == 1 && r.spans.items[0].off == 23);
   CHECK(r.values.len == 1 && r.values.items[0].str.data == other.data);
}

static void test_split(void) {
   op_result r = run(OP_CUT, REQUEST, S("?"), 0);
   CHECK(!r.failed && r.values.len == 2);
   CHECK(slice_at(r.values.items[0].str, REQUEST, 0, 17));
   CHECK(slice_at(r.values.items[1].str, REQUEST, 18, REQUEST.len - 18));
   CHECK(r.spans.len == 1 && r.spans.items[0].off == 17);

   r = run(OP_EACH_SPLIT, S("a,,b"), S(","), 0);
   CHECK(r.values.len == 3 && r.values.items[1].str.len == 0);
   CHECK(r.buffers.len == 0);

   // string_split allocates only the array; the items are slices.
   string path = S("usr/local/bin");
   r = run(OP_SPLIT, path, S("/"), 0);
   CHECK(r.values.len == 3 && r.buffers.len == 1);
   CHECK(slice_at(r.values.items[1].str, path, 4, 5));
   buffer arr = r.buffers.items[0];
   CHECK(arr.structs && arr.len == 3 * sizeof(string));
   // The array in the arena holds the very structs that were returned.
   CHECK(((const string *)arr.data)[2].data == path.data + 10);
}

static void test_transforms_copy(void) {
   string city = S("Kraków");
   op_result r = run(OP_UPPER, city, S(""), 0);
   CHECK(r.values.len == 1 && r.buffers.len == 1);
   string up = r.values.items[0].str;
   buffer b = r.buffers.items[0];
   CHECK(up.data != city.data && (const u8 *)up.data == b.data);
   CHECK(b.len == 7 && b.extra == 1 && b.data[b.len] == 0);
   CHECK(up.data[0] == 'K' && up.data[1] == 'R');

   // A replace with no match still returns a new string.
   string abc = S("abc");
   r = run2(OP_REPLACE, (op_args){.s = abc, .text = S("x"), .text2 = S("y")});
   CHECK(r.buffers.len == 1 && r.values.items[0].str.data != abc.data);
}

static void test_parse(void) {
   op_result r = run(OP_TO_I64, S("-42"), S(""), 0);
   CHECK(!r.failed && string_eq(r.value, S("true, out = -42")));
   r = run(OP_TO_I64, S(" -42"), S(""), 0);
   CHECK(r.failed);
}

static void test_utf8(void) {
   op_result r = run(OP_RUNES, S("café"), S(""), 0);
   CHECK(r.runes.len == 4 && r.runes.items[3].size == 2);
   CHECK(r.runes.items[3].r == 0xE9);
   r = run(OP_RUNES, S("a\xff"), S(""), 0);
   CHECK(r.runes.len == 2 && r.runes.items[1].r == RUNE_INVALID);
   string word = S("café!");
   r = run(OP_UTF8_PREFIX, word, S(""), 4);
   CHECK(r.values.len == 1 && slice_at(r.values.items[0].str, word, 0, 5));
}

static void test_builder(void) {
   // "Brno, Kraków" is 13 bytes (cap 16); ", Ljubljana" takes it to 24, so
   // the buffer doubles to 32 and the first one is left behind.
   op_result r =
       run(OP_BUILDER, S("Brno Kraków Ljubljana Tallinn"), S(", "), 3);
   int stale = 0;
   for (usize i = 0; i < r.buffers.len; i++)
      stale += r.buffers.items[i].stale;
   CHECK(stale == 1);
   buffer live = r.buffers.items[r.buffers.len - 1];
   CHECK(!live.stale && live.len == 24 && live.len + live.extra == 32);
   // The old buffer comes first in the arena: realloc never grows in place.
   CHECK(r.buffers.items[0].data < live.data);
   CHECK((const u8 *)r.values.items[0].str.data == live.data);
}

static void test_chain_names(void) {
   // Step 2 of a chain: input r1, output r2. Quoted text keeps its "s".
   op_result r = run2(OP_TRIM_PREFIX, (op_args){.s = S("s says"),
                                                .text = S("s "),
                                                .in_name = S("r1"),
                                                .out_name = S("r2")});
   CHECK(
       string_eq(r.call, S("string r2 = string_trim_prefix(r1, S(\"s \"));")));
   CHECK(string_eq(r.values.items[0].label, S("r2")));
   CHECK(string_eq(r.out, S("says")));
   // An apostrophe-quoted char is not the variable s either.
   r = run2(OP_INDEX_OF_CHAR,
            (op_args){.s = S("xs"), .text = S("s"), .in_name = S("r3")});
   CHECK(string_eq(r.call, S("string_index_of_char(r3, 's')")));
   CHECK(OP_INFO[OP_UPPER].chain && !OP_INFO[OP_SPLIT].chain);
}

int main(void) {
   test_chain_names();
   test_slices_point_into_source();
   test_search();
   test_split();
   test_transforms_copy();
   test_parse();
   test_utf8();
   test_builder();
   arena_release(&data);
   arena_release(&scratch);
   if (failures) {
      fprintf(stderr, "%d check(s) failed\n", failures);
      return 1;
   }
   printf("ops_test: all checks passed\n");
   return 0;
}
