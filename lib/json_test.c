#define BASE_IMPLEMENTATION
#define JSON_IMPLEMENTATION
#include "json.h"

#include <locale.h>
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

static int test_report(const char *name) {
   if (failures) {
      fprintf(stderr, "%s: %d failure(s)\n", name, failures);
      return 1;
   }
   printf("%s: ok\n", name);
   return 0;
}

static arena a;

static json *parse(const char *s) {
   return json_parse(&a, string_view(s));
}

static bool str_is(string s, const char *want) {
   return string_eq(s, string_view(want));
}

static void test_values(void) {
   json *j = parse(" {\"a\": [1, -2.5e2, true, false, null, \"x\"],"
                   " \"b\": {\"c\": \"d\"}, \"a\": 0} ");
   CHECK(j && j->type == JSON_OBJECT && j->len == 3);
   json *x = json_get(j, S("a")); // the first "a" wins
   CHECK(x && x->type == JSON_ARRAY && x->len == 6);
   CHECK(json_num(json_at(x, 0), 0) == 1);
   CHECK(json_num(json_at(x, 1), 0) == -250);
   CHECK(json_int(json_at(x, 1), 0) == -250);
   CHECK(json_bool(json_at(x, 2)) && !json_bool(json_at(x, 3)));
   CHECK(json_at(x, 4)->type == JSON_NULL);
   CHECK(str_is(json_str(json_at(x, 5)), "x"));
   CHECK(json_at(x, 6) == NULL);
   CHECK(str_is(json_str(json_get(json_get(j, S("b")), S("c"))), "d"));
   // Lookups chain through NULL and the wrong type.
   CHECK(json_get(json_get(j, S("nope")), S("c")) == NULL);
   CHECK(json_str(json_get(j, S("nope"))).len == 0);
   CHECK(json_num(json_get(j, S("b")), 7) == 7);
   CHECK(json_int(json_get(j, S("nope")), 9) == 9);
   CHECK(json_at(j, 0) == NULL);

   j = parse("[]");
   CHECK(j && j->type == JSON_ARRAY && j->len == 0);
   j = parse("{}");
   CHECK(j && j->type == JSON_OBJECT && j->len == 0);
   j = parse("\"\"");
   CHECK(j && j->type == JSON_STRING && j->str.len == 0);
}

static void test_strings(void) {
   json *j = parse("\"a\\\"\\\\\\/\\b\\f\\n\\r\\t\\u00e9\\ud83d\\ude00\\ud800z\"");
   CHECK(j && j->type == JSON_STRING);
   const char want[] = "a\"\\/\b\f\n\r\t\xc3\xa9\xf0\x9f\x98\x80\xef\xbf\xbdz";
   CHECK(j && j->str.len == sizeof(want) - 1 &&
         memcmp(j->str.data, want, sizeof(want) - 1) == 0);

   j = parse("\"a\\u0000b\"");
   CHECK(j && j->str.len == 3 && j->str.data[1] == '\0' &&
         j->str.data[2] == 'b');
}

static void test_invalid(void) {
   const char *bad[] = {
       "",      " ",      "[",         "[1,]",    "{\"a\"}", "{\"a\":1,}",
       "{a:1}", "\"abc",  "\"\\x\"",   "\"\\u12\"", "tru",   "nul",
       "-",     "1 2",    "\"a\nb\"",  "[1]x",    "01x",    "{\"a\":}",
   };
   for (usize i = 0; i < ARRAY_SIZE(bad); i++) {
      if (parse(bad[i])) {
         fprintf(stderr, "accepted: %s\n", bad[i]);
         failures++;
      }
   }
   CHECK(json_parse(&a, (string){0}) == NULL);

   // Only text.len bytes are read.
   CHECK(json_parse(&a, string_view_bytes("[1]]", 3)) != NULL);

   char deep[200];
   memset(deep, '[', 64);
   memset(deep + 64, ']', 64);
   CHECK(json_parse(&a, string_view_bytes(deep, 128)) != NULL);
   memset(deep, '[', 65);
   memset(deep + 65, ']', 65);
   CHECK(json_parse(&a, string_view_bytes(deep, 130)) == NULL);
}

static void test_writer(void) {
   string_builder sb = sb_init(&a);
   sb_append(&sb, S("{\"s\":"));
   json_write_string(&sb, string_view_bytes("q\"\\\n\x01\xc3\xa9", 7));
   sb_append(&sb, S(",\"n\":["));
   json_write_number(&sb, 42);
   sb_push(&sb, ',');
   json_write_number(&sb, -0.5);
   sb_push(&sb, ',');
   json_write_number(&sb, 0.0 / 0.0);
   sb_append(&sb, S("]}"));
   string out = sb_string(&sb);
   CHECK(str_is(out, "{\"s\":\"q\\\"\\\\\\n\\u0001\xc3\xa9\","
                     "\"n\":[42,-0.5,null]}"));

   // What it writes parses back.
   json *j = json_parse(&a, out);
   CHECK(j && str_is(json_str(json_get(j, S("s"))), "q\"\\\n\x01\xc3\xa9"));
   CHECK(json_num(json_at(json_get(j, S("n")), 1), 0) == -0.5);

   string_builder e = sb_init(&a);
   json_write_string(&e, S(""));
   CHECK(str_is(sb_string(&e), "\"\""));
}

static void test_locale(void) {
   // A locale with ',' as the decimal point must not change JSON numbers.
   const char *names[] = {"de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "nl_NL.UTF-8"};
   const char *got = NULL;
   for (usize i = 0; i < ARRAY_SIZE(names) && !got; i++)
      got = setlocale(LC_NUMERIC, names[i]);
   if (!got) {
      printf("json_test: no comma locale installed, skipping locale test\n");
      return;
   }
   CHECK(json_num(json_at(parse("[1.5]"), 0), 0) == 1.5);
   string_builder sb = sb_init(&a);
   json_write_number(&sb, 2.25);
   CHECK(str_is(sb_string(&sb), "2.25"));
   setlocale(LC_NUMERIC, "C");
}

int main(void) {
   test_values();
   test_strings();
   test_invalid();
   test_writer();
   test_locale();
   arena_release(&a);
   return test_report("json_test");
}
