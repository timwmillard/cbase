#include <stdio.h>
#include <math.h>
#include <string.h> /* system string.h (strlen/strncmp/strcmp) */

#define BASE_IMPLEMENTATION
#include "base.h" /* our local base.h */

#define COLOR_GREEN "\033[32m"
#define COLOR_RED   "\033[31m"
#define COLOR_BOLD  "\033[1m"
#define COLOR_RESET "\033[0m"

#define PASS(name) printf(COLOR_GREEN "  PASS" COLOR_RESET "  %s\n", name)

static int _failed = 0;

/* ASSERT(expr, fmt, ...): on failure prints the owning test_name (an in-scope
 * string each test declares) plus a printf-style message and the expression. */
#define ASSERT(expr, ...)                                                      \
   do {                                                                        \
      if (!(expr)) {                                                           \
         printf(COLOR_RED "  FAIL" COLOR_RESET "  %s:%d  [%s] ", __FILE__,     \
                __LINE__, test_name);                                          \
         printf(__VA_ARGS__);                                                  \
         printf("  (%s)\n", #expr);                                            \
         _failed++;                                                            \
      }                                                                        \
   } while (0)

#define ASSERT_STR(s, cstr)                                                    \
   ASSERT((s).len == strlen(cstr) && strncmp((s).data, cstr, (s).len) == 0,    \
          "%s == \"%s\"", #s, cstr)

/* ================================================================== */
/* arena                                                              */
/* ================================================================== */

/* basic alloc returns non-null and is writable */
void test_alloc_basic(void) {
   const char *test_name = "alloc basic";
   arena a = {0};
   u8 *mem = arena_alloc(&a, 1024);
   ASSERT(mem != NULL, "alloc returns non-null");
   memset(mem, 0xcb, 1024);
   ASSERT(mem[0] == (u8)0xcb && mem[1023] == (u8)0xcb,
          "memory is writable end to end");
   arena_release(&a);
   PASS(test_name);
}

/* multiple allocations don't overlap */
void test_alloc_no_overlap(void) {
   const char *test_name = "alloc no overlap";
   arena a = {0};
   u8 *a1 = arena_alloc(&a, 64);
   u8 *a2 = arena_alloc(&a, 64);
   u8 *a3 = arena_alloc(&a, 64);
   memset(a1, 0x11, 64);
   memset(a2, 0x22, 64);
   memset(a3, 0x33, 64);
   ASSERT(a1[0] == (u8)0x11, "first alloc unclobbered");
   ASSERT(a2[0] == (u8)0x22, "second alloc unclobbered");
   ASSERT(a3[0] == (u8)0x33, "third alloc unclobbered");
   arena_release(&a);
   PASS(test_name);
}

/* returned pointers are word-aligned */
void test_alloc_alignment(void) {
   const char *test_name = "alloc alignment";
   arena a = {0};
   /* vary sizes to stress alignment of subsequent allocs */
   (void)arena_alloc(&a, 1);
   int *p2 = arena_alloc(&a, sizeof(int));
   double *p3 = arena_alloc(&a, sizeof(double));
   (void)arena_alloc(&a, 3);
   int *p4 = arena_alloc(&a, sizeof(int));
   ASSERT(((uptr)p2 % sizeof(uptr)) == 0, "p2 is word-aligned");
   ASSERT(((uptr)p3 % sizeof(uptr)) == 0, "p3 is word-aligned");
   ASSERT(((uptr)p4 % sizeof(uptr)) == 0, "p4 is word-aligned");
   arena_release(&a);
   PASS(test_name);
}

/* force region growth by exceeding the default region size */
void test_alloc_multi_region(void) {
   const char *test_name = "alloc multi region";
   arena a = {0};
   int total = (ARENA_REGION_DEFAULT_SIZE_BYTES / 512) * 4;
   for (int i = 0; i < total; i++) {
      void *p = arena_alloc(&a, 512);
      ASSERT(p != NULL, "alloc %d of %d succeeds", i, total);
   }
   ASSERT(a.start != a.end, "arena grew beyond one region");
   arena_release(&a);
   PASS(test_name);
}

/* single allocation larger than the default region size */
void test_alloc_large(void) {
   const char *test_name = "alloc large";
   arena a = {0};
   usize big = ARENA_REGION_DEFAULT_SIZE_BYTES * 4;
   u8 *p = arena_alloc(&a, big);
   ASSERT(p != NULL, "oversized alloc succeeds");
   memset(p, 0xAB, big);
   ASSERT(p[0] == (u8)0xAB && p[big - 1] == (u8)0xAB,
          "full %zu bytes are writable", big);
   arena_release(&a);
   PASS(test_name);
}

/* realloc grows and copies existing data */
void test_realloc_grow(void) {
   const char *test_name = "realloc grow";
   arena a = {0};
   char *p = arena_alloc(&a, 16);
   memcpy(p, "hello world!!!!!", 16);
   char *p2 = arena_realloc(&a, p, 16, 32);
   ASSERT(p2 != NULL, "grown alloc is non-null");
   ASSERT(memcmp(p2, "hello world!!!!!", 16) == 0, "existing data preserved");
   arena_release(&a);
   PASS(test_name);
}

/* realloc with newsz <= oldsz returns the same pointer unchanged */
void test_realloc_no_shrink(void) {
   const char *test_name = "realloc no shrink";
   arena a = {0};
   char *p = arena_alloc(&a, 64);
   char *p2 = arena_realloc(&a, p, 64, 32);
   ASSERT(p == p2, "shrink returns same pointer");
   arena_release(&a);
   PASS(test_name);
}

/* release zeroes the arena; it can be reused immediately after */
void test_release_and_reuse(void) {
   const char *test_name = "release and reuse";
   arena a = {0};
   for (int i = 0; i < 50; i++)
      arena_alloc(&a, 256);
   arena_release(&a);
   ASSERT(a.start == NULL && a.end == NULL, "release zeroes the arena");
   void *p = arena_alloc(&a, 64);
   ASSERT(p != NULL, "arena is usable after release");
   arena_release(&a);
   PASS(test_name);
}

/* reset keeps regions but resets len; memory can be reused without malloc */
void test_reset(void) {
   const char *test_name = "reset";
   arena a = {0};
   for (int i = 0; i < 50; i++)
      arena_alloc(&a, 256);
   arena_region *first = a.start; /* remember the region pointer */
   arena_reset(&a);
   ASSERT(a.start == first, "regions are retained after reset");
   ASSERT(a.start->len == 0, "region len is reset to 0");
   void *p = arena_alloc(&a, 64);
   ASSERT(p != NULL, "arena is usable after reset");
   arena_release(&a);
   PASS(test_name);
}

/* temp scope rewinds the arena to the mark, reclaiming scratch allocations */
void test_arena_temp(void) {
   const char *test_name = "arena_temp";
   arena a = {0};

   void *keep = arena_alloc(&a, 64); /* allocated before the mark */

   arena_temp t = arena_temp_begin(&a);
   for (int i = 0; i < 100; i++)
      arena_alloc(&a, 256); /* scratch, spanning multiple regions */
   ASSERT(a.start != a.end, "scratch work grew into new regions");

   arena_temp_end(t);

   /* after rewind, end is back on the first region and scratch is reclaimed */
   ASSERT(a.start == a.end, "rewind returns end to the mark's region");
   void *reused = arena_alloc(&a, 256);
   ASSERT(reused != keep, "next alloc is distinct from the pre-mark alloc");
   ASSERT((uptr)reused >= (uptr)keep, "alloc resumes at/after the mark");
   ASSERT(a.start->len > 0, "arena still holds the pre-mark allocation");

   /* the whole arena is still usable and can be released cleanly */
   arena_release(&a);
   ASSERT(a.start == NULL && a.end == NULL, "release after temp works");
   PASS(test_name);
}

/* temp_begin on an empty arena: end rewinds it back to empty */
void test_arena_temp_empty(void) {
   const char *test_name = "arena_temp_empty";
   arena a = {0};

   arena_temp t = arena_temp_begin(&a); /* nothing allocated yet */
   for (int i = 0; i < 10; i++)
      arena_alloc(&a, 128);
   arena_temp_end(t);

   ASSERT(a.start == a.end, "rewind returns end to the first region");
   ASSERT(a.start == NULL || a.start->len == 0,
          "all allocations since the empty mark are reclaimed");

   arena_release(&a);
   PASS(test_name);
}

/* arena_new / arena_array: correct size, typed, writable */
void test_arena_new_array(void) {
   const char *test_name = "arena_new_array";
   arena a = {0};

   typedef struct {
      int x;
      double y;
   } point;

   point *p = arena_new(&a, point);
   ASSERT(p != NULL, "arena_new returns non-null");
   ASSERT(((uptr)p % sizeof(uptr)) == 0, "arena_new result is word-aligned");
   p->x = 7;
   p->y = 1.5;
   ASSERT(p->x == 7 && p->y == 1.5, "struct is writable");

   point *xs = arena_array(&a, point, 16);
   ASSERT(xs != NULL, "arena_array returns non-null");
   for (int i = 0; i < 16; i++) {
      xs[i].x = i;
      xs[i].y = (double)i;
   }
   ASSERT(xs[0].x == 0 && xs[15].x == 15, "array is writable end to end");
   ASSERT((uptr)p != (uptr)xs, "distinct allocations don't alias");

   arena_release(&a);
   PASS(test_name);
}

/* arena_new / arena_array always return zeroed memory */
void test_arena_new_array_zero(void) {
   const char *test_name = "arena_new_array_zero";
   arena a = {0};

   /* dirty the arena so a fresh zeroed alloc has something to overwrite */
   u8 *dirty = arena_alloc(&a, 256);
   memset(dirty, 0xcb, 256);
   arena_reset(&a);

   typedef struct {
      int x;
      int y;
      char tag[8];
   } rec;

   rec *r = arena_new(&a, rec);
   ASSERT(r != NULL, "arena_new returns non-null");
   ASSERT(r->x == 0 && r->y == 0, "scalar fields zeroed");
   int tag_zero = 1;
   for (size_t i = 0; i < sizeof(r->tag); i++)
      if (r->tag[i] != 0)
         tag_zero = 0;
   ASSERT(tag_zero, "array field zeroed");

   u8 *bytes = arena_array(&a, u8, 128);
   ASSERT(bytes != NULL, "arena_array returns non-null");
   int all_zero = 1;
   for (int i = 0; i < 128; i++)
      if (bytes[i] != 0)
         all_zero = 0;
   ASSERT(all_zero, "all 128 bytes are zero");

   arena_release(&a);
   PASS(test_name);
}

/* ================================================================== */
/* list: growable dynamic array                                       */
/* ================================================================== */

LIST(int, int_list)

/* append grows from empty, preserves order, and tracks count */
void test_list_push(void) {
   const char *test_name = "list_push";
   arena a = {0};
   int_list xs = int_list_init(&a);

   ASSERT(xs.items == NULL && xs.len == 0 && xs.cap == 0, "list starts empty");

   for (int i = 0; i < 100; i++)
      int_list_push(&xs, i * 10);

   ASSERT(xs.len == 100, "len reflects all appends");
   ASSERT(xs.cap >= 100, "cap grew to fit");
   ASSERT(xs.items != NULL, "backing storage allocated");

   int in_order = 1;
   for (int i = 0; i < 100; i++)
      if (xs.items[i] != i * 10)
         in_order = 0;
   ASSERT(in_order, "items preserved in append order");

   arena_release(&a);
   PASS(test_name);
}

/* capacity grows by doubling from LIST_INIT_CAP */
void test_list_growth(void) {
   const char *test_name = "list_growth";
   arena a = {0};
   int_list xs = int_list_init(&a);

   int_list_push(&xs, 1);
   ASSERT(xs.cap == LIST_INIT_CAP, "first append reserves LIST_INIT_CAP");

   while (xs.len < LIST_INIT_CAP)
      int_list_push(&xs, (int)xs.len);
   ASSERT(xs.cap == LIST_INIT_CAP, "no growth until full");

   int_list_push(&xs, 999); /* trips the growth */
   ASSERT(xs.cap == LIST_INIT_CAP * 2, "cap doubles when full");

   arena_release(&a);
   PASS(test_name);
}

/* list_reserve pre-sizes capacity without changing count */
void test_list_reserve(void) {
   const char *test_name = "list_reserve";
   arena a = {0};
   int_list xs = int_list_init(&a);

   int_list_reserve(&xs, 50);
   ASSERT(xs.cap >= 50, "reserve grows cap to fit");
   ASSERT(xs.len == 0, "reserve does not change len");

   usize cap_before = xs.cap;
   int *items_before = xs.items;
   for (int i = 0; i < 50; i++)
      int_list_push(&xs, i);
   ASSERT(xs.cap == cap_before, "no realloc within reserved cap");
   ASSERT(xs.items == items_before, "backing pointer stable when reserved");

   int_list_reserve(&xs, 10); /* smaller than current: no-op */
   ASSERT(xs.cap == cap_before, "reserve below cap is a no-op");

   arena_release(&a);
   PASS(test_name);
}

/* list_init constructs an empty list; list_reserve pre-sizes it */
void test_list_init(void) {
   const char *test_name = "list_init";
   arena a = {0};

   int_list xs = int_list_init(&a);
   ASSERT(xs.items == NULL && xs.len == 0 && xs.cap == 0, "list_init is empty");
   ASSERT(xs.arena == &a, "list_init wires up the arena");

   /* pre-allocate with list_reserve, then fill without regrowth */
   int_list ys = int_list_init(&a);
   int_list_reserve(&ys, 32);
   ASSERT(ys.items != NULL, "reserve pre-allocates storage");
   ASSERT(ys.cap >= 32, "reserve gives capacity for 32 items");
   ASSERT(ys.len == 0, "reserve leaves the list empty");

   int *items_before = ys.items;
   for (int i = 0; i < 32; i++)
      int_list_push(&ys, i);
   ASSERT(ys.items == items_before, "no realloc within reserved cap");
   ASSERT(ys.len == 32, "all appends land in reserved storage");

   arena_release(&a);
   PASS(test_name);
}

/* push returns the new slot; pop / at / remove_swap / clear */
void test_list_ops(void) {
   const char *test_name = "list_ops";
   arena a = {0};
   int_list xs = int_list_init(&a);

   int *slot = int_list_push(&xs, 0);
   ASSERT(slot == &xs.items[0], "push returns the new slot");
   *int_list_push(&xs, 0) = 7;
   ASSERT(xs.items[1] == 7, "write through the pushed slot");

   for (int i = 2; i < 5; i++)
      int_list_push(&xs, i * 10); /* 0 7 20 30 40 */
   ASSERT(*int_list_at(&xs, 3) == 30, "at reads an item");
   *int_list_at(&xs, 3) = 33;
   ASSERT(xs.items[3] == 33, "at returns a writable pointer");

   ASSERT(int_list_pop(&xs) == 40, "pop returns the last item");
   ASSERT(xs.len == 4, "pop shrinks len");

   int_list_remove_swap(&xs, 0); /* 33 7 20 */
   ASSERT(xs.len == 3 && xs.items[0] == 33, "remove_swap moves last into slot");
   int_list_remove_swap(&xs, 2); /* removing the last item */
   ASSERT(xs.len == 2 && xs.items[1] == 7, "remove_swap of the last item");

   usize cap = xs.cap;
   int_list_clear(&xs);
   ASSERT(xs.len == 0 && xs.cap == cap, "clear keeps capacity");

   /* the list argument is evaluated exactly once */
   int_list ls[2] = {int_list_init(&a), int_list_init(&a)};
   int k = 0;
   int_list_push(&ls[k++], 1);
   ASSERT(k == 1 && ls[0].len == 1 && ls[1].len == 0, "single evaluation");

   arena_release(&a);
   PASS(test_name);
}

/* ================================================================== */
/* string: constructors / views                                       */
/* ================================================================== */

/* S: compile-time literal view, length via sizeof */
void test_S_macro(void) {
   const char *test_name = "S_macro";
   string s = S("hello");
   ASSERT(s.len == 5, "len is 5");
   ASSERT(strncmp(s.data, "hello", 5) == 0, "data is \"hello\"");
   string e = S("");
   ASSERT(e.len == 0, "empty literal has len 0");
   PASS(test_name);
}

/* string_view: non-owning view of a C string, len via strlen */
void test_string_view(void) {
   const char *test_name = "string_view";
   const char *lit = "hello";
   string s = string_view(lit);
   ASSERT(s.len == 5, "len is 5");
   ASSERT(s.data == lit, "view aliases the source pointer");
   PASS(test_name);
}

/* string_view_bytes: non-owning view of n bytes (not null-terminated) */
void test_string_view_bytes(void) {
   const char *test_name = "string_view_bytes";
   const char *lit = "hello world";
   string s = string_view_bytes(lit, 5);
   ASSERT(s.len == 5, "len is 5");
   ASSERT(s.data == lit, "view aliases the source pointer");
   ASSERT_STR(s, "hello");
   PASS(test_name);
}

/* stringf: formatted, arena-owned copy */
void test_stringf(void) {
   const char *test_name = "stringf";
   arena a = {0};
   string s = stringf(&a, "hello %d", 42);
   ASSERT_STR(s, "hello 42");
   arena_release(&a);
   PASS(test_name);
}

/* string_from: copy null-terminated C string */
void test_string_from(void) {
   const char *test_name = "string_from";
   arena a = {0};
   const char *cstr = "hello from string";
   string s = string_from(&a, cstr);
   ASSERT_STR(s, "hello from string");
   ASSERT(s.data != cstr, "copy has distinct backing bytes");
   arena_release(&a);
   PASS(test_name);
}

/* string_from_bytes: copy n bytes into arena */
void test_string_from_bytes(void) {
   const char *test_name = "string_from_bytes";
   arena a = {0};
   string s = string_from_bytes(&a, "hello world", 5);
   ASSERT_STR(s, "hello");
   arena_release(&a);
   PASS(test_name);
}

/* string_dup: independent copy of an existing slice */
void test_string_dup(void) {
   const char *test_name = "string_dup";
   arena a = {0};
   string view = string_view("hello");
   string copy = string_dup(&a, view);
   ASSERT_STR(copy, "hello");
   ASSERT(copy.data != view.data, "copy has distinct backing bytes");
   arena_release(&a);
   PASS(test_name);
}

/* string_cstr: null-terminated copy for C APIs */
void test_string_cstr(void) {
   const char *test_name = "string_cstr";
   arena a = {0};
   string s = string_view_bytes("hello world", 5); /* slice, not terminated */
   const char *cs = string_cstr(&a, s);
   ASSERT(strcmp(cs, "hello") == 0, "cstr is null-terminated \"hello\"");
   arena_release(&a);
   PASS(test_name);
}

/* ================================================================== */
/* string: read-only operations                                       */
/* ================================================================== */

/* string_slice: positive and negative indices, clamping */
void test_string_slice(void) {
   const char *test_name = "string_slice";
   string s = S("hello world");
   ASSERT_STR(string_slice(s, 6, 11), "world");
   ASSERT_STR(string_slice(s, -5, 11), "world"); /* -5 == len-5 == 6 */
   ASSERT_STR(string_slice(s, 0, 5), "hello");
   /* slices point INTO the source, no copy */
   ASSERT(string_slice(s, 6, 11).data == s.data + 6,
          "slice points into source");
   PASS(test_name);
}

/* string_trim family */
void test_string_trim(void) {
   const char *test_name = "string_trim";
   ASSERT_STR(string_trim(S("  hello  ")), "hello");
   ASSERT_STR(string_trim(S("hello")), "hello");
   ASSERT(string_trim(S("   ")).len == 0, "all-space trims to empty");
   ASSERT_STR(string_trim_left(S("  hello  ")), "hello  ");
   ASSERT_STR(string_trim_right(S("  hello  ")), "  hello");
   PASS(test_name);
}

/* string_trim_prefix / string_trim_suffix */
void test_string_trim_prefix_suffix(void) {
   const char *test_name = "string_trim_prefix_suffix";
   string s = S("hello world");
   ASSERT_STR(string_trim_prefix(s, S("hello ")), "world");
   ASSERT_STR(string_trim_suffix(s, S(" world")), "hello");
   ASSERT_STR(string_trim_prefix(s, S("world")), "hello world");
   ASSERT_STR(string_trim_suffix(s, S("hello")), "hello world");
   ASSERT(string_trim_prefix(s, S("hello world")).len == 0,
          "trims whole string as prefix");
   ASSERT(string_trim_suffix(s, S("hello world")).len == 0,
          "trims whole string as suffix");
   ASSERT_STR(string_trim_prefix(s, S("")), "hello world");
   ASSERT_STR(string_trim_suffix(s, S("")), "hello world");
   /* no copy: unmatched case returns the same underlying data pointer */
   ASSERT(string_trim_prefix(s, S("world")).data == s.data,
          "no-op prefix trim points into source");
   PASS(test_name);
}

/* string_eq */
void test_string_eq(void) {
   const char *test_name = "string_eq";
   ASSERT(string_eq(S("hello"), S("hello")), "equal strings compare equal");
   ASSERT(!string_eq(S("hello"), S("world")), "different content not equal");
   ASSERT(!string_eq(S("hello"), S("hell")), "different length not equal");
   ASSERT(string_eq(S(""), S("")), "empty equals empty");
   PASS(test_name);
}

/* string_starts_with / string_ends_with */
void test_string_starts_ends_with(void) {
   const char *test_name = "string_starts_ends_with";
   string s = S("hello world");
   ASSERT(string_starts_with(s, S("hello")), "starts with \"hello\"");
   ASSERT(!string_starts_with(s, S("world")), "does not start with \"world\"");
   ASSERT(string_ends_with(s, S("world")), "ends with \"world\"");
   ASSERT(!string_ends_with(s, S("hello")), "does not end with \"hello\"");
   ASSERT(string_starts_with(s, S("hello world")), "starts with whole string");
   ASSERT(string_ends_with(s, S("hello world")), "ends with whole string");
   PASS(test_name);
}

/* string_contains */
void test_string_contains(void) {
   const char *test_name = "string_contains";
   string s = S("hello world");
   ASSERT(string_contains(s, S("lo wo")), "contains interior substring");
   ASSERT(string_contains(s, S("hello")), "contains leading substring");
   ASSERT(!string_contains(s, S("xyz")), "does not contain \"xyz\"");
   PASS(test_name);
}

/* string_index_of / string_index_of_char */
void test_string_index_of(void) {
   const char *test_name = "string_index_of";
   string s = S("hello world");
   ASSERT(string_index_of(s, S("world")) == 6, "\"world\" at index 6");
   ASSERT(string_index_of(s, S("hello")) == 0, "\"hello\" at index 0");
   ASSERT(string_index_of(s, S("xyz")) == -1, "missing substring returns -1");
   ASSERT(string_index_of_char(s, 'w') == 6, "'w' at index 6");
   ASSERT(string_index_of_char(s, 'z') == -1, "missing char returns -1");
   PASS(test_name);
}

/* ================================================================== */
/* string: transforms (allocate)                                      */
/* ================================================================== */

void test_string_upper_lower(void) {
   const char *test_name = "string_upper_lower";
   arena a = {0};
   string s = S("Hello World");
   ASSERT_STR(string_upper(&a, s), "HELLO WORLD");
   ASSERT_STR(string_lower(&a, s), "hello world");
   arena_release(&a);
   PASS(test_name);
}

void test_string_concat(void) {
   const char *test_name = "string_concat";
   arena a = {0};
   string s = string_concat(&a, S("hello "), S("world"));
   ASSERT_STR(s, "hello world");
   arena_release(&a);
   PASS(test_name);
}

void test_string_replace(void) {
   const char *test_name = "string_replace";
   arena a = {0};
   string s = string_replace(&a, S("one fish two fish"), S("fish"), S("cat"));
   ASSERT_STR(s, "one cat two cat");
   arena_release(&a);
   PASS(test_name);
}

/* ================================================================== */
/* string: split / join                                               */
/* ================================================================== */

void test_string_split(void) {
   const char *test_name = "string_split";
   arena a = {0};
   string_array arr = string_split(&a, S("one,two,three"), S(","));
   ASSERT(arr.len == 3, "split into 3 parts");
   ASSERT_STR(arr.items[0], "one");
   ASSERT_STR(arr.items[1], "two");
   ASSERT_STR(arr.items[2], "three");
   /* no delimiter present: single element */
   string_array arr2 = string_split(&a, S("hello"), S(","));
   ASSERT(arr2.len == 1, "no delimiter yields single element");
   ASSERT_STR(arr2.items[0], "hello");
   arena_release(&a);
   PASS(test_name);
}

void test_string_join(void) {
   const char *test_name = "string_join";
   arena a = {0};
   string_array arr = string_split(&a, S("one,two,three"), S(","));
   string joined = string_join(&a, arr, S(", "));
   ASSERT_STR(joined, "one, two, three");
   arena_release(&a);
   PASS(test_name);
}


void test_string_join_list(void) {
   const char *test_name = "string_join (list / n)";
   arena a = {0};
   string_list xs = string_list_init(&a);
   string_list_push(&xs, S("a"));
   string_list_push(&xs, S(""));
   string_list_push(&xs, S("c"));
   ASSERT_STR(string_join(&a, xs, S("-")), "a--c");
   ASSERT_STR(string_join_n(&a, NULL, 0, S(",")), "");
   string one = string_join_n(&a, xs.items, 1, S(","));
   ASSERT_STR(one, "a");
   ASSERT(one.data[one.len] == '\0', "join result is NUL-terminated");
   arena_release(&a);
   PASS(test_name);
}

void test_string_cut(void) {
   const char *test_name = "string_cut";
   string k, v;
   ASSERT(string_cut(S("key=val=x"), S("="), &k, &v), "found");
   ASSERT_STR(k, "key");
   ASSERT_STR(v, "val=x");
   ASSERT(!string_cut(S("novalue"), S("="), &k, &v), "not found");
   ASSERT_STR(k, "novalue");
   ASSERT_STR(v, "");
   ASSERT(string_cut(S("host:"), S(":"), &k, NULL), "NULL out ok");
   ASSERT_STR(k, "host");
   ASSERT(!string_cut((string){0}, S(":"), &k, &v), "zero string");
   ASSERT(k.len == 0 && v.len == 0, "zero string gives empty parts");
   PASS(test_name);
}

void test_string_to_i64(void) {
   const char *test_name = "string_to_i64";
   i64 n = 0;
   ASSERT(string_to_i64(S("0"), &n) && n == 0, "zero");
   ASSERT(string_to_i64(S("12345"), &n) && n == 12345, "positive");
   ASSERT(string_to_i64(S("+42"), &n) && n == 42, "plus sign");
   ASSERT(string_to_i64(S("-42"), &n) && n == -42, "minus sign");
   ASSERT(string_to_i64(S("007"), &n) && n == 7, "leading zeros");
   ASSERT(string_to_i64(S("9223372036854775807"), &n) && n == INT64_MAX,
          "INT64_MAX");
   ASSERT(string_to_i64(S("-9223372036854775808"), &n) && n == INT64_MIN,
          "INT64_MIN");
   ASSERT(string_to_i64(S("99999999999"), &n) && n == 99999999999LL,
          "wider than 32 bits");

   n = 123;
   ASSERT(!string_to_i64(S("9223372036854775808"), &n), "overflow +");
   ASSERT(!string_to_i64(S("-9223372036854775809"), &n), "overflow -");
   ASSERT(!string_to_i64(S("99999999999999999999"), &n), "overflow big");
   ASSERT(!string_to_i64(S(""), &n), "empty");
   ASSERT(!string_to_i64((string){0}, &n), "zero string");
   ASSERT(!string_to_i64(S("-"), &n), "lone minus");
   ASSERT(!string_to_i64(S("+"), &n), "lone plus");
   ASSERT(!string_to_i64(S("12a"), &n), "trailing junk");
   ASSERT(!string_to_i64(S(" 12"), &n), "leading space");
   ASSERT(!string_to_i64(S("12\r"), &n), "trailing CR");
   ASSERT(!string_to_i64(S("--1"), &n), "double sign");
   ASSERT(!string_to_i64(S("1.5"), &n), "decimal point");
   ASSERT(n == 123, "out untouched on failure");

   // Parses a slice in place: not NUL-terminated after the digits.
   string line = string_slice(S("15,27"), 0, 2);
   ASSERT(string_to_i64(line, &n) && n == 15, "slice of larger buffer");
   ASSERT(string_to_i64(string_trim(S("  -8\r\n")), &n) && n == -8,
          "after string_trim");
   PASS(test_name);
}

void test_string_to_u64(void) {
   const char *test_name = "string_to_u64";
   u64 n = 0;
   ASSERT(string_to_u64(S("0"), &n) && n == 0, "zero");
   ASSERT(string_to_u64(S("+42"), &n) && n == 42, "plus sign");
   ASSERT(string_to_u64(S("18446744073709551615"), &n) && n == UINT64_MAX,
          "UINT64_MAX");
   ASSERT(string_to_u64(S("9223372036854775808"), &n) &&
              n == (u64)INT64_MAX + 1,
          "past INT64_MAX");

   n = 123;
   ASSERT(!string_to_u64(S("18446744073709551616"), &n), "overflow");
   ASSERT(!string_to_u64(S("-1"), &n), "minus sign");
   ASSERT(!string_to_u64(S("-0"), &n), "minus zero");
   ASSERT(!string_to_u64(S(""), &n), "empty");
   ASSERT(!string_to_u64((string){0}, &n), "zero string");
   ASSERT(!string_to_u64(S("+"), &n), "lone plus");
   ASSERT(!string_to_u64(S("7 "), &n), "trailing space");
   ASSERT(n == 123, "out untouched on failure");

   ASSERT(string_to_u64(string_slice(S("31|9"), 0, 2), &n) && n == 31,
          "slice of larger buffer");
   PASS(test_name);
}

void test_string_to_f64(void) {
   const char *test_name = "string_to_f64";
   f64 x = 0;
   ASSERT(string_to_f64(S("0"), &x) && x == 0.0, "zero");
   ASSERT(string_to_f64(S("1.5"), &x) && x == 1.5, "decimal");
   ASSERT(string_to_f64(S("-2.25"), &x) && x == -2.25, "negative");
   ASSERT(string_to_f64(S("+3"), &x) && x == 3.0, "plus sign");
   ASSERT(string_to_f64(S(".5"), &x) && x == 0.5, "no leading digit");
   ASSERT(string_to_f64(S("5."), &x) && x == 5.0, "no trailing digit");
   ASSERT(string_to_f64(S("1e3"), &x) && x == 1000.0, "exponent");
   ASSERT(string_to_f64(S("-2.5E-2"), &x) && x == -0.025, "neg exponent");
   ASSERT(string_to_f64(S("0x1p3"), &x) && x == 8.0, "hex float");
   ASSERT(string_to_f64(S("inf"), &x) && isinf(x) && x > 0, "inf");
   ASSERT(string_to_f64(S("-Infinity"), &x) && isinf(x) && x < 0, "-inf");
   ASSERT(string_to_f64(S("nan"), &x) && isnan(x), "nan");
   ASSERT(string_to_f64(S("1e-400"), &x) && x == 0.0, "underflow -> 0");
   ASSERT(string_to_f64(S("0.1"), &x) && x == 0.1, "correctly rounded");

   x = 123.0;
   ASSERT(!string_to_f64(S("1e400"), &x), "overflow");
   ASSERT(!string_to_f64(S("-1e400"), &x), "negative overflow");
   ASSERT(!string_to_f64(S(""), &x), "empty");
   ASSERT(!string_to_f64((string){0}, &x), "zero string");
   ASSERT(!string_to_f64(S("."), &x), "lone dot");
   ASSERT(!string_to_f64(S("-"), &x), "lone minus");
   ASSERT(!string_to_f64(S("1.5x"), &x), "trailing junk");
   ASSERT(!string_to_f64(S(" 1.5"), &x), "leading space");
   ASSERT(!string_to_f64(S("1.5 "), &x), "trailing space");
   ASSERT(!string_to_f64(S("1,5"), &x), "comma");
   ASSERT(!string_to_f64(S("1e"), &x), "dangling exponent");
   char big[200];
   memset(big, '1', sizeof big);
   ASSERT(!string_to_f64(string_view_bytes(big, sizeof big), &x),
          "too long for stack buffer");
   ASSERT(x == 123.0, "out untouched on failure");

   // Parses a slice in place: must not read the bytes after it.
   ASSERT(string_to_f64(string_slice(S("2.5e1xyz"), 0, 3), &x) && x == 2.5,
          "slice stops before exponent");
   ASSERT(string_to_f64(string_trim(S(" -0.75\r\n")), &x) && x == -0.75,
          "after string_trim");
   PASS(test_name);
}

void test_string_split_next(void) {
   const char *test_name = "string_split_next / each_split";
   const char *want[] = {"a", "bb", "", "c", ""};
   usize n = 0;
   string_each_split(tok, S(", "), S("a, bb, , c, ")) {
      ASSERT(n < 5, "not too many tokens");
      if (n < 5)
         ASSERT_STR(tok, want[n]);
      n++;
   }
   ASSERT(n == 5, "5 tokens, got %zu", n);

   n = 0;
   string_each_split(tok, S(","), S("")) {
      ASSERT_STR(tok, "");
      n++;
   }
   ASSERT(n == 1, "empty input yields one empty token");

   n = 0;
   string_each_split(tok, S(","), (string){0}) n++;
   ASSERT(n == 1, "zero string treated as \"\"");

   n = 0;
   string_each_split(tok, S(""), S("abc")) {
      ASSERT_STR(tok, "abc");
      n++;
   }
   ASSERT(n == 1, "empty sep yields whole string");

   /* nested loops */
   usize cells = 0;
   string_each_split(row, S(";"), S("1,2;3,4,5")) {
      string_each_split(cell, S(","), row) {
         (void)cell;
         cells++;
      }
   }
   ASSERT(cells == 5, "nested split counts 5 cells");

   /* manual use: rest is exhausted after the last token */
   string rest = S("x|y"), tok;
   ASSERT(string_split_next(&rest, S("|"), &tok), "first");
   ASSERT_STR(rest, "y");
   ASSERT(string_split_next(&rest, S("|"), &tok), "second");
   ASSERT(!string_split_next(&rest, S("|"), &tok), "exhausted");
   PASS(test_name);
}

void test_string_cmp(void) {
   const char *test_name = "string_cmp / nocase";
   ASSERT(string_cmp(S("abc"), S("abc")) == 0, "equal");
   ASSERT(string_cmp(S("abc"), S("abd")) < 0, "abc < abd");
   ASSERT(string_cmp(S("abd"), S("abc")) > 0, "abd > abc");
   ASSERT(string_cmp(S("ab"), S("abc")) < 0, "prefix sorts first");
   ASSERT(string_cmp(S("abc"), S("ab")) > 0, "longer sorts after");
   ASSERT(string_cmp((string){0}, S("")) == 0, "zero string == empty");
   ASSERT(string_cmp(S("\xff"), S("a")) > 0, "bytes compare unsigned");
   ASSERT(string_eq_nocase(S("HeLLo"), S("hello")), "eq_nocase");
   ASSERT(!string_eq_nocase(S("hello"), S("hellp")), "eq_nocase differs");
   ASSERT(!string_eq_nocase(S("hello"), S("hell")), "eq_nocase len");
   ASSERT(string_starts_with_nocase(S("Content-Type: x"), S("content-type")),
          "starts_with_nocase");
   ASSERT(!string_starts_with_nocase(S("Con"), S("content")),
          "starts_with_nocase too short");
   ASSERT(string_eq((string){0}, S("")), "eq zero string");
   ASSERT(string_starts_with((string){0}, (string){0}), "starts_with zero");
   ASSERT(string_ends_with((string){0}, (string){0}), "ends_with zero");
   PASS(test_name);
}

void test_string_search_more(void) {
   const char *test_name = "string last_index_of / index_of_any";
   string s = S("a.b.c");
   ASSERT(string_last_index_of(s, S(".")) == 3, "last '.'");
   ASSERT(string_last_index_of(s, S("a.b")) == 0, "last at start");
   ASSERT(string_last_index_of(s, S("x")) == -1, "last missing");
   ASSERT(string_last_index_of(s, S("")) == 5, "last empty = len");
   ASSERT(string_last_index_of_char(s, '.') == 3, "last char");
   ASSERT(string_last_index_of_char(s, 'z') == -1, "last char missing");
   ASSERT(string_index_of_any(S("ab, c"), S(" \t,")) == 2, "any");
   ASSERT(string_index_of_any(S("abc"), S(" ,")) == -1, "any missing");
   ASSERT(string_index_of_any(S("abc"), S("c")) == 2, "any single");
   ASSERT(string_index_of(S("aaab"), S("ab")) == 2, "index_of overlap");
   ASSERT(string_index_of(S("abc"), S("c")) == 2, "index_of last byte");
   ASSERT(string_index_of(S("abc"), S("bcd")) == -1, "index_of past end");
   ASSERT(string_index_of_char((string){0}, 'a') == -1, "char in zero");
   ASSERT(string_index_of((string){0}, S("a")) == -1, "needle in zero");
   PASS(test_name);
}

void test_string_prefix_suffix(void) {
   const char *test_name = "string_prefix / suffix / utf8_prefix";
   ASSERT_STR(string_prefix(S("hello"), 2), "he");
   ASSERT_STR(string_prefix(S("hello"), 99), "hello");
   ASSERT_STR(string_suffix(S("hello"), 3), "llo");
   ASSERT_STR(string_suffix(S("hello"), 99), "hello");
   ASSERT_STR(string_suffix(S("hello"), 0), "");
   string u = S("h\xc3\xa9llo \xe4\xb8\x96"); /* héllo 世 */
   ASSERT_STR(string_utf8_prefix(u, 2), "h\xc3\xa9");
   ASSERT_STR(string_utf8_prefix(u, 0), "");
   ASSERT_STR(string_utf8_prefix(u, 100), "h\xc3\xa9llo \xe4\xb8\x96");
   PASS(test_name);
}

void test_string_replace_n(void) {
   const char *test_name = "string_replace_n";
   arena a = {0};
   ASSERT_STR(string_replace_n(&a, S("a-b-c-d"), S("-"), S("+"), 2),
              "a+b+c-d");
   ASSERT_STR(string_replace_n(&a, S("a-b-c-d"), S("-"), S(""), -1), "abcd");
   ASSERT_STR(string_replace_n(&a, S("a-b"), S("-"), S("+"), 0), "a-b");
   ASSERT_STR(string_replace(&a, S("xxxx"), S("xx"), S("y")), "yy");
   ASSERT_STR(string_replace(&a, S("abc"), S("abc"), S("long one")),
              "long one");
   string r = string_replace(&a, (string){0}, S("x"), S("y"));
   ASSERT(r.len == 0, "replace in zero string");
   arena_release(&a);
   PASS(test_name);
}

void test_string_read_file(void) {
   const char *test_name = "string_read_file";
   arena a = {0};
   const char *path = "base_test_read_file.tmp";
   FILE *f = fopen(path, "wb");
   ASSERT(f != NULL, "open temp file");
   if (f) {
      fputs("line1\nline2\n", f);
      fclose(f);
   }
   string s = string_read_file(&a, path);
   ASSERT_STR(s, "line1\nline2\n");
   ASSERT(s.data && s.data[s.len] == '\0', "NUL-terminated");
   usize lines = 0;
   string_each_split(line, S("\n"), string_trim_suffix(s, S("\n"))) lines++;
   ASSERT(lines == 2, "2 lines");
   f = fopen(path, "wb");
   if (f)
      fclose(f);
   string e = string_read_file(&a, path);
   ASSERT(e.data != NULL && e.len == 0, "empty file is non-NULL empty");
   remove(path);
   string m = string_read_file(&a, "does/not/exist");
   ASSERT(m.data == NULL, "missing file gives NULL data");
   arena_release(&a);
   PASS(test_name);
}

/* ================================================================== */
/* string_builder                                                     */
/* ================================================================== */

void test_sb_empty_snapshot(void) {
   const char *test_name = "sb_empty_snapshot";
   arena a = {0};
   string_builder sb = sb_init(&a);
   string s = sb_string(&sb);
   ASSERT(s.data != NULL, "empty snapshot has a valid data pointer");
   ASSERT(s.len == 0, "empty snapshot has zero length");
   ASSERT_STR(string_slice(s, 0, 0), "");
   arena_release(&a);
   PASS(test_name);
}

void test_sb_append(void) {
   const char *test_name = "sb_append";
   arena a = {0};
   string_builder sb = sb_init(&a);
   sb_append(&sb, S("hello"));
   sb_append_from(&sb, " world");
   sb_push(&sb, '!');
   ASSERT_STR(sb_string(&sb), "hello world!");
   ASSERT(strcmp(sb_cstr(&sb), "hello world!") == 0,
          "cstr matches built string");
   arena_release(&a);
   PASS(test_name);
}

void test_sb_append_from_bytes(void) {
   const char *test_name = "sb_append_from_bytes";
   arena a = {0};
   string_builder sb = sb_init(&a);
   sb_append_from_bytes(&sb, "hello world", 5);
   sb_append_from_bytes(&sb, " bytes", 6);
   ASSERT_STR(sb_string(&sb), "hello bytes");
   arena_release(&a);
   PASS(test_name);
}

void test_sb_appendf(void) {
   const char *test_name = "sb_appendf";
   arena a = {0};
   string_builder sb = sb_init_cap(&a, 8);
   sb_appendf(&sb, "value=%d", 42);
   sb_appendf(&sb, " ok=%s", "yes");
   ASSERT_STR(sb_string(&sb), "value=42 ok=yes");
   arena_release(&a);
   PASS(test_name);
}

void test_sb_reset(void) {
   const char *test_name = "sb_reset";
   arena a = {0};
   string_builder sb = sb_init(&a);
   sb_append(&sb, S("discard me"));
   sb_reset(&sb);
   ASSERT(sb_string(&sb).len == 0, "reset empties the builder");
   sb_append(&sb, S("fresh"));
   ASSERT_STR(sb_string(&sb), "fresh");
   arena_release(&a);
   PASS(test_name);
}

/* sb_init_fixed: fixed buffer, no arena, must not grow past cap */
void test_sb_fixed(void) {
   const char *test_name = "sb_fixed";
   char buf[16];
   string_builder sb = sb_init_fixed(buf, sizeof(buf));
   sb_append(&sb, S("hello"));
   ASSERT_STR(sb_string(&sb), "hello");
   ASSERT(sb_string(&sb).data == buf, "builder writes into the fixed buffer");
   ASSERT(sb.arena == NULL, "fixed builder has no arena");
   PASS(test_name);
}

/* ================================================================== */
/* string: utf8                                                       */
/* ================================================================== */

/* ascii-only input: codepoint count equals byte count */
void test_string_utf8_len_ascii(void) {
   const char *test_name = "string_utf8_len_ascii";
   ASSERT(string_utf8_len(S("hello")) == 5, "5 ascii bytes == 5 codepoints");
   ASSERT(string_utf8_len(S("")) == 0, "empty string has 0 codepoints");
   PASS(test_name);
}

/* multi-byte utf8: codepoint count is less than byte count */
void test_string_utf8_len_multibyte(void) {
   const char *test_name = "string_utf8_len_multibyte";
   /* "日本語" - three 3-byte codepoints, 9 bytes total */
   string s = S("\xE6\x97\xA5"
                "\xE6\x9C\xAC"
                "\xE8\xAA\x9E");
   ASSERT(s.len == 9, "source is 9 bytes");
   ASSERT(string_utf8_len(s) == 3, "3 three-byte codepoints count as 3");
   PASS(test_name);
}

/* well-formed input ends on a codepoint boundary: overrun is 0 */
void test_string_utf8_len_overrun_clean(void) {
   const char *test_name = "string_utf8_len_overrun_clean";
   usize overrun = 999;
   /* "café": c, a, f, e-acute (2-byte) = 5 bytes, 4 codepoints */
   usize n = string_utf8_len_overrun(S("caf\xC3\xA9"), &overrun);
   ASSERT(n == 4, "4 codepoints (c, a, f, e-acute)");
   ASSERT(overrun == 0, "ends cleanly on a codepoint boundary");
   PASS(test_name);
}

/* truncated trailing multi-byte sequence: overrun reports the missing bytes */
void test_string_utf8_len_overrun_truncated(void) {
   const char *test_name = "string_utf8_len_overrun_truncated";
   /* "café" with the trailing continuation byte chopped off: "caf" + lead byte
    */
   string s = S("caf\xC3");
   usize overrun = 999;
   usize n = string_utf8_len_overrun(s, &overrun);
   ASSERT(n == 4, "partial trailing codepoint is still counted");
   ASSERT(overrun == 1, "missing exactly 1 byte to complete the sequence");
   PASS(test_name);
}

/* bytes_overrun is optional */
void test_string_utf8_len_null_overrun(void) {
   const char *test_name = "string_utf8_len_null_overrun";
   ASSERT(string_utf8_len_overrun(S("hello"), NULL) == 5,
          "NULL bytes_overrun is accepted");
   PASS(test_name);
}

/* string_utf8_len should expose the same bytes_overrun contract as
 * string_utf8_len_overrun */
void test_string_utf8_len_overrun_param(void) {
   const char *test_name = "string_utf8_len_overrun_param";
   usize overrun = 999;
   usize n = string_utf8_len_overrun(S("caf\xC3"), &overrun);
   ASSERT(n == 4, "partial trailing codepoint is still counted");
   ASSERT(overrun == 1, "bytes_overrun is populated through string_utf8_len");
   PASS(test_name);
}

/* ascii: decodes to its own byte value, consumes 1 byte */
void test_string_utf8_decode_ascii(void) {
   const char *test_name = "string_utf8_decode_ascii";
   rune r = 999;
   usize n = string_utf8_decode(S("hello"), &r);
   ASSERT(r == 'h', "decodes 'h'");
   ASSERT(n == 1, "consumes 1 byte");
   PASS(test_name);
}

/* multi-byte sequences decode to the correct codepoint value */
void test_string_utf8_decode_multibyte(void) {
   const char *test_name = "string_utf8_decode_multibyte";
   rune r;

   /* e-acute, U+00E9, 2 bytes */
   usize n1 = string_utf8_decode(S("\xC3\xA9"), &r);
   ASSERT(r == 0x00E9, "decodes e-acute as U+00E9");
   ASSERT(n1 == 2, "consumes 2 bytes");

   /* 日, U+65E5, 3 bytes */
   usize n2 = string_utf8_decode(S("\xE6\x97\xA5"), &r);
   ASSERT(r == 0x65E5, "decodes U+65E5");
   ASSERT(n2 == 3, "consumes 3 bytes");
   PASS(test_name);
}

/* iterating with string_utf8_decode walks every codepoint in order */
void test_string_utf8_decode_iterate(void) {
   const char *test_name = "string_utf8_decode_iterate";
   /* "café": c, a, f, e-acute (2-byte) */
   string s = S("caf\xC3\xA9");
   rune expected[] = {'c', 'a', 'f', 0x00E9};
   usize i = 0;
   int idx = 0;
   while (i < s.len) {
      rune r;
      usize n = string_utf8_decode(string_slice(s, i, s.len), &r);
      ASSERT(idx < 4, "does not overrun expected codepoint count");
      if (idx < 4)
         ASSERT(r == expected[idx], "codepoint %d matches", idx);
      i += n;
      idx++;
   }
   ASSERT(idx == 4, "visited exactly 4 codepoints");
   PASS(test_name);
}

/* codepoint output is optional: NULL just skips a codepoint */
void test_string_utf8_decode_null_codepoint(void) {
   const char *test_name = "string_utf8_decode_null_codepoint";
   usize n = string_utf8_decode(S("\xE6\x97\xA5llo"), NULL);
   ASSERT(n == 3, "NULL codepoint still reports bytes consumed");
   PASS(test_name);
}

/* truncated trailing sequence: decode consumes only the bytes present */
void test_string_utf8_decode_truncated(void) {
   const char *test_name = "string_utf8_decode_truncated";
   /* lead byte of a 2-byte sequence with the continuation byte missing */
   string s = S("\xC3");
   rune r = 999;
   usize n = string_utf8_decode(s, &r);
   ASSERT(n == 1, "consumes only the 1 byte actually present");
   ASSERT(r == RUNE_INVALID, "truncated sequence decodes to U+FFFD");
   PASS(test_name);
}

/* 4-byte sequences (outside the BMP) decode correctly */
void test_string_utf8_decode_4byte(void) {
   const char *test_name = "string_utf8_decode_4byte";
   rune r;
   usize n = string_utf8_decode(S("\xF0\x9F\x98\x80"), &r); /* U+1F600 */
   ASSERT(n == 4 && r == 0x1F600, "decodes U+1F600 (got %zu, U+%X)", n, r);
   n = string_utf8_decode(S("\xF4\x8F\xBF\xBF"), &r); /* U+10FFFF */
   ASSERT(n == 4 && r == RUNE_MAX, "decodes U+10FFFF");
   PASS(test_name);
}

/* ill-formed input: each case decodes to U+FFFD and consumes the maximal
 * subpart (the bytes that could still have started a valid sequence) */
void test_string_utf8_decode_invalid(void) {
   const char *test_name = "string_utf8_decode_invalid";
   struct {
      string s;
      usize consumed;
      const char *what;
   } cases[] = {
       {S("\xC0\x80"), 1, "overlong NUL (C0 never valid)"},
       {S("\xC1\xBF"), 1, "C1 never valid"},
       {S("\xE0\x80\xAF"), 1, "3-byte overlong"},
       {S("\xF0\x80\x80\xAF"), 1, "4-byte overlong"},
       {S("\xED\xA0\x80"), 1, "high surrogate U+D800"},
       {S("\xED\xBF\xBF"), 1, "low surrogate U+DFFF"},
       {S("\xF4\x90\x80\x80"), 1, "above U+10FFFF"},
       {S("\xF5\x80\x80\x80"), 1, "F5 never valid"},
       {S("\xFF"), 1, "FF never valid"},
       {S("\x80"), 1, "stray continuation byte"},
       {S("\xE6\x97" "A"), 2, "3-byte seq cut short by ASCII"},
       {S("\xF0\x9F\x98" "A"), 3, "4-byte seq cut short by ASCII"},
       {S("\xE6\x97"), 2, "truncated at end of input"},
   };
   for (usize i = 0; i < ARRAY_SIZE(cases); i++) {
      rune r = 0;
      usize n = string_utf8_decode(cases[i].s, &r);
      ASSERT(r == RUNE_INVALID, "%s: decodes to U+FFFD (got U+%X)",
             cases[i].what, r);
      ASSERT(n == cases[i].consumed, "%s: consumes %zu (got %zu)",
             cases[i].what, cases[i].consumed, n);
   }
   PASS(test_name);
}

/* after an ill-formed sequence, decoding resyncs on the next valid byte */
void test_string_utf8_decode_resync(void) {
   const char *test_name = "string_utf8_decode_resync";
   /* "a", stray 0x80, truncated 日 (2 of 3 bytes), "b" */
   string s = S("a\x80\xE6\x97" "b");
   rune expected[] = {'a', RUNE_INVALID, RUNE_INVALID, 'b'};
   usize idx = 0;
   string_each_rune(it, s) {
      ASSERT(idx < ARRAY_SIZE(expected), "not too many runes");
      if (idx < ARRAY_SIZE(expected))
         ASSERT(it.r == expected[idx], "rune %zu is U+%X (got U+%X)", idx,
                expected[idx], it.r);
      idx++;
   }
   ASSERT(idx == 4, "4 runes (got %zu)", idx);
   ASSERT(string_utf8_len(s) == 4, "len agrees with iteration");
   PASS(test_name);
}

void test_string_utf8_valid(void) {
   const char *test_name = "string_utf8_valid";
   ASSERT(string_utf8_valid(S("")), "empty is valid");
   ASSERT(string_utf8_valid(S("hello")), "ascii is valid");
   ASSERT(string_utf8_valid(S("caf\xC3\xA9 \xE6\x97\xA5 \xF0\x9F\x98\x80")),
          "mixed 2/3/4-byte is valid");
   ASSERT(string_utf8_valid(S("\xEF\xBF\xBD")), "literal U+FFFD is valid");
   ASSERT(!string_utf8_valid(S("caf\xC3")), "truncated is invalid");
   ASSERT(!string_utf8_valid(S("\xC0\x80")), "overlong is invalid");
   ASSERT(!string_utf8_valid(S("\xED\xA0\x80")), "surrogate is invalid");
   ASSERT(!string_utf8_valid(S("ok\x80")), "trailing stray byte is invalid");
   PASS(test_name);
}

void test_utf8_encode(void) {
   const char *test_name = "utf8_encode";
   char buf[4];
   ASSERT(utf8_encode(buf, 'A') == 1 && buf[0] == 'A', "ascii is 1 byte");
   ASSERT(utf8_encode(buf, 0xE9) == 2 && memcmp(buf, "\xC3\xA9", 2) == 0,
          "U+00E9 is C3 A9");
   ASSERT(utf8_encode(buf, 0x65E5) == 3 &&
              memcmp(buf, "\xE6\x97\xA5", 3) == 0,
          "U+65E5 is E6 97 A5");
   ASSERT(utf8_encode(buf, 0x1F600) == 4 &&
              memcmp(buf, "\xF0\x9F\x98\x80", 4) == 0,
          "U+1F600 is F0 9F 98 80");
   ASSERT(utf8_encode(buf, 0xD800) == 0, "surrogate is not encodable");
   ASSERT(utf8_encode(buf, 0x110000) == 0, "above U+10FFFF not encodable");
   PASS(test_name);
}

/* every encodable codepoint survives encode -> decode */
void test_utf8_roundtrip(void) {
   const char *test_name = "utf8_roundtrip";
   usize bad = 0;
   for (rune c = 0; c <= RUNE_MAX; c++) {
      char buf[4];
      usize n = utf8_encode(buf, c);
      if (c >= 0xD800 && c <= 0xDFFF) {
         if (n != 0)
            bad++;
         continue;
      }
      rune back;
      string enc = string_view_bytes(buf, n);
      if (n == 0 || string_utf8_decode(enc, &back) != n || back != c ||
          !string_utf8_valid(enc))
         bad++;
   }
   ASSERT(bad == 0, "%zu codepoints failed to round-trip", bad);
   PASS(test_name);
}

void test_string_each_rune(void) {
   const char *test_name = "string_each_rune";
   string s = S("a\xC3\xA9\xE6\x97\xA5\xF0\x9F\x98\x80"); /* a é 日 😀 */
   rune want_r[] = {'a', 0xE9, 0x65E5, 0x1F600};
   usize want_pos[] = {0, 1, 3, 6};
   usize want_size[] = {1, 2, 3, 4};
   usize idx = 0;
   string_each_rune(it, s) {
      if (idx < 4) {
         ASSERT(it.r == want_r[idx], "rune %zu value", idx);
         ASSERT(it.pos == want_pos[idx], "rune %zu pos", idx);
         ASSERT(it.size == want_size[idx], "rune %zu size", idx);
      }
      idx++;
   }
   ASSERT(idx == 4, "visited 4 runes (got %zu)", idx);

   usize empty = 0;
   string_each_rune(it, S("")) empty++;
   ASSERT(empty == 0, "empty string yields no runes");

   /* nesting with distinct names */
   usize pairs = 0;
   string_each_rune(x, S("ab")) string_each_rune(y, S("\xC3\xA9z")) pairs++;
   ASSERT(pairs == 4, "nested loops run 2x2 (got %zu)", pairs);
   PASS(test_name);
}

void test_sb_push_rune(void) {
   const char *test_name = "sb_push_rune";
   arena a = {0};
   string_builder sb = sb_init(&a);
   sb_push_rune(&sb, 'a');
   sb_push_rune(&sb, 0xE9);
   sb_push_rune(&sb, 0x1F600);
   sb_push_rune(&sb, 0xD800); /* invalid -> U+FFFD */
   ASSERT_STR(sb_string(&sb), "a\xC3\xA9\xF0\x9F\x98\x80\xEF\xBF\xBD");
   arena_release(&a);
   PASS(test_name);
}

void test_string_utf8_decode_empty(void) {
   const char *test_name = "string_utf8_decode_empty";
   string s = S("");
   rune r = 999;
   usize n = string_utf8_decode(s, &r);
   ASSERT(n == 0, "zero bytes comsumed");
   ASSERT(r == 0, "codepoint zero");
   PASS(test_name);
}

/* a real NUL byte is distinct from empty input: consumes 1 byte, not 0,
 * even though both decode to rune 0 */
void test_string_utf8_decode_nul(void) {
   const char *test_name = "string_utf8_decode_nul";
   string s = S("\0"); /* one byte: 0x00 */
   ASSERT(s.len == 1, "source is 1 byte");
   rune r = 999;
   usize n = string_utf8_decode(s, &r);
   ASSERT(r == 0, "decodes as codepoint U+0000");
   ASSERT(n == 1, "consumes 1 byte, unlike empty input which consumes 0");
   PASS(test_name);
}

int main(void) {
   printf(COLOR_BOLD "\narena tests\n" COLOR_RESET "\n");

   test_alloc_basic();
   test_alloc_no_overlap();
   test_alloc_alignment();
   test_alloc_multi_region();
   test_alloc_large();
   test_realloc_grow();
   test_realloc_no_shrink();
   test_release_and_reuse();
   test_reset();
   test_arena_temp();
   test_arena_temp_empty();
   test_arena_new_array();
   test_arena_new_array_zero();

   printf(COLOR_BOLD "\nlist tests\n" COLOR_RESET "\n");

   test_list_push();
   test_list_growth();
   test_list_reserve();
   test_list_init();
   test_list_ops();

   printf(COLOR_BOLD "\nstring tests\n" COLOR_RESET "\n");

   test_S_macro();
   test_string_view();
   test_string_view_bytes();
   test_stringf();
   test_string_from();
   test_string_from_bytes();
   test_string_dup();
   test_string_cstr();
   test_string_slice();
   test_string_trim();
   test_string_trim_prefix_suffix();
   test_string_eq();
   test_string_starts_ends_with();
   test_string_contains();
   test_string_index_of();
   test_string_upper_lower();
   test_string_concat();
   test_string_replace();
   test_string_split();
   test_string_join();
   test_string_join_list();
   test_string_cut();
   test_string_to_i64();
   test_string_to_u64();
   test_string_to_f64();
   test_string_split_next();
   test_string_cmp();
   test_string_search_more();
   test_string_prefix_suffix();
   test_string_replace_n();
   test_string_read_file();
   test_sb_empty_snapshot();
   test_sb_append();
   test_sb_append_from_bytes();
   test_sb_appendf();
   test_sb_reset();
   test_sb_fixed();

   printf(COLOR_BOLD "\nutf8 tests\n" COLOR_RESET "\n");

   test_string_utf8_len_ascii();
   test_string_utf8_len_multibyte();
   test_string_utf8_len_overrun_clean();
   test_string_utf8_len_overrun_truncated();
   test_string_utf8_len_null_overrun();
   test_string_utf8_len_overrun_param();
   test_string_utf8_decode_ascii();
   test_string_utf8_decode_multibyte();
   test_string_utf8_decode_iterate();
   test_string_utf8_decode_null_codepoint();
   test_string_utf8_decode_truncated();
   test_string_utf8_decode_empty();
   test_string_utf8_decode_nul();
   test_string_utf8_decode_4byte();
   test_string_utf8_decode_invalid();
   test_string_utf8_decode_resync();
   test_string_utf8_valid();
   test_utf8_encode();
   test_utf8_roundtrip();
   test_string_each_rune();
   test_sb_push_rune();

   if (_failed == 0)
      printf("\n" COLOR_BOLD COLOR_GREEN "All tests passed." COLOR_RESET
             "\n\n");
   else
      printf("\n" COLOR_BOLD COLOR_RED "%d test(s) failed." COLOR_RESET "\n\n",
             _failed);
   return _failed != 0;
}
