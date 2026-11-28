#define WEBC_JSON_IMPLEMENTATION
#include "webc_json.h"

#include <locale.h>
#include <string.h>

#include "test.h"

static json *parse(const char *s) {
   return json_parse(s, strlen(s));
}

static bool valid(const char *s) {
   json *j = parse(s);
   json_free(j);
   return j != NULL;
}

static void test_values(void) {
   json *j = parse(" {\"a\": [1, -2.5e2, true, false, null, \"x\"],"
                   " \"b\": {\"c\": \"d\"}, \"a\": 0} ");
   CHECK(j && j->type == JSON_OBJECT && j->len == 3);
   const json *a = json_get(j, "a"); // the first "a" wins
   CHECK(a && a->type == JSON_ARRAY && a->len == 6);
   CHECK(json_num(json_at(a, 0), 0) == 1);
   CHECK(json_num(json_at(a, 1), 0) == -250);
   CHECK(json_int(json_at(a, 1), 0) == -250);
   CHECK(json_bool(json_at(a, 2)) && !json_bool(json_at(a, 3)));
   CHECK(json_at(a, 4)->type == JSON_NULL);
   CHECK(strcmp(json_str(json_at(a, 5)), "x") == 0);
   CHECK(json_at(a, 6) == NULL);
   CHECK(strcmp(json_str(json_get(json_get(j, "b"), "c")), "d") == 0);
   // Lookups chain through NULL and the wrong type.
   CHECK(json_get(json_get(j, "nope"), "c") == NULL);
   CHECK(strcmp(json_str(json_get(j, "nope")), "") == 0);
   CHECK(json_num(json_get(j, "b"), 7) == 7);
   CHECK(json_int(json_get(j, "nope"), 9) == 9);
   CHECK(json_at(j, 0) == NULL);
   json_free(j);

   j = parse("[]");
   CHECK(j && j->type == JSON_ARRAY && j->len == 0);
   json_free(j);
   j = parse("{}");
   CHECK(j && j->type == JSON_OBJECT && j->len == 0);
   json_free(j);
   j = parse("\"\"");
   CHECK(j && j->type == JSON_STRING && j->str && j->str_len == 0);
   json_free(j);
}

static void test_strings(void) {
   json *j = parse("\"a\\\"\\\\\\/\\b\\f\\n\\r\\t\\u00e9\\ud83d\\ude00\\ud800z\"");
   CHECK(j && j->type == JSON_STRING);
   const char want[] = "a\"\\/\b\f\n\r\t\xc3\xa9\xf0\x9f\x98\x80\xef\xbf\xbdz";
   CHECK(j && j->str_len == sizeof(want) - 1 &&
         memcmp(j->str, want, sizeof(want)) == 0);
   json_free(j);

   j = parse("\"a\\u0000b\"");
   CHECK(j && j->str_len == 3 && j->str[1] == '\0' && j->str[2] == 'b');
   json_free(j);
}

static void test_invalid(void) {
   const char *bad[] = {
       "",      " ",      "[",         "[1,]",    "{\"a\"}", "{\"a\":1,}",
       "{a:1}", "\"abc",  "\"\\x\"",   "\"\\u12\"", "tru",   "nul",
       "-",     "1 2",    "\"a\nb\"",  "[1]x",    "01x",    "{\"a\":}",
   };
   for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
      if (valid(bad[i])) {
         fprintf(stderr, "accepted: %s\n", bad[i]);
         failures++;
      }
   }
   CHECK(json_parse(NULL, 0) == NULL);

   // Not NUL-terminated: only len bytes are read.
   CHECK(json_parse("[1]]", 3) != NULL);
   json_free(json_parse("[1]]", 3));

   char deep[200];
   memset(deep, '[', 64);
   memset(deep + 64, ']', 64);
   CHECK(json_parse(deep, 128) != NULL);
   json_free(json_parse(deep, 128));
   memset(deep, '[', 65);
   memset(deep + 65, ']', 65);
   CHECK(json_parse(deep, 130) == NULL);
}

static void test_writer(void) {
   json_buf b = {0};
   json_buf_raw(&b, "{\"s\":");
   json_buf_string(&b, "q\"\\\n\x01\xc3\xa9", 7);
   json_buf_raw(&b, ",\"n\":[");
   json_buf_number(&b, 42);
   json_buf_raw(&b, ",");
   json_buf_number(&b, -0.5);
   json_buf_raw(&b, ",");
   json_buf_number(&b, 0.0 / 0.0);
   json_buf_raw(&b, "]}");
   CHECK(!b.failed);
   CHECK(strcmp(b.data, "{\"s\":\"q\\\"\\\\\\n\\u0001\xc3\xa9\","
                        "\"n\":[42,-0.5,null]}") == 0);

   // What it writes parses back.
   json *j = json_parse(b.data, b.len);
   CHECK(j && strcmp(json_str(json_get(j, "s")), "q\"\\\n\x01\xc3\xa9") == 0);
   CHECK(json_num(json_at(json_get(j, "n"), 1), 0) == -0.5);
   json_free(j);
   json_buf_free(&b);
   CHECK(b.data == NULL && b.len == 0);

   json_buf e = {0};
   json_buf_string(&e, "", 0);
   CHECK(e.len == 2 && strcmp(e.data, "\"\"") == 0);
   json_buf_free(&e);
}

static void test_locale(void) {
   // A locale with ',' as the decimal point must not change JSON numbers.
   const char *names[] = {"de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "nl_NL.UTF-8"};
   const char *got = NULL;
   for (size_t i = 0; i < 4 && !got; i++)
      got = setlocale(LC_NUMERIC, names[i]);
   if (!got) {
      printf("json_test: no comma locale installed, skipping locale test\n");
      return;
   }
   json *j = parse("[1.5]");
   CHECK(json_num(json_at(j, 0), 0) == 1.5);
   json_free(j);
   json_buf b = {0};
   json_buf_number(&b, 2.25);
   CHECK(b.data && strcmp(b.data, "2.25") == 0);
   json_buf_free(&b);
   setlocale(LC_NUMERIC, "C");
}

int main(void) {
   test_values();
   test_strings();
   test_invalid();
   test_writer();
   test_locale();
   return test_report("json_test");
}
