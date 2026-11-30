#define BASE_IMPLEMENTATION
#define JSON_IMPLEMENTATION
#define PHX_JSON_IMPLEMENTATION
#include "phx_json.h"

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

static bool parse(const char *s, phx_msg *m) {
   return phx_parse(&a, string_view(s), m);
}

static bool str_is(string s, const char *want) {
   return string_eq(s, string_view(want));
}

int main(void) {
   phx_msg m;
   CHECK(parse("[\"1\",\"2\",\"room:abc\",\"phx_reply\","
               "{\"status\":\"ok\",\"response\":{\"you\":\"p1\"}}]",
               &m));
   CHECK(str_is(m.join_ref, "1") && str_is(m.ref, "2"));
   CHECK(str_is(m.topic, "room:abc"));
   CHECK(str_is(m.event, "phx_reply"));
   CHECK(str_is(phx_reply_status(&m), "ok"));
   CHECK(str_is(json_str(json_get(phx_reply_response(&m), S("you"))), "p1"));

   // A broadcast: null refs, and no status or response.
   CHECK(parse("[null,null,\"room:abc\",\"state\",{\"round\":2}]", &m));
   CHECK(m.join_ref.len == 0 && m.ref.len == 0);
   CHECK(json_int(json_get(m.payload, S("round")), 0) == 2);
   CHECK(phx_reply_status(&m).len == 0);
   CHECK(phx_reply_response(&m) == NULL);

   const char *bad[] = {
       "[]",
       "{}",
       "not json",
       "[null,null,\"t\",\"e\"]",
       "[null,null,\"t\",\"e\",{},1]",
       "[null,null,1,\"e\",{}]",
       "[null,null,\"t\",2,{}]",
       "[null,null,\"t\",\"e\",[]]",
   };
   for (usize i = 0; i < ARRAY_SIZE(bad); i++)
      CHECK(!parse(bad[i], &m));

   string_builder sb = sb_init(&a);
   phx_write(&sb, S("1"), S("3"), S("room:a\"b"), S("phx_join"),
             S("{\"name\":\"x\"}"));
   CHECK(str_is(sb_string(&sb), "[\"1\",\"3\",\"room:a\\\"b\",\"phx_join\","
                                "{\"name\":\"x\"}]"));
   sb = sb_init(&a);
   phx_write(&sb, (string){0}, S(""), S("phoenix"), S("heartbeat"),
             (string){0});
   string hb = sb_string(&sb);
   CHECK(str_is(hb, "[null,null,\"phoenix\",\"heartbeat\",{}]"));

   // Round trip.
   CHECK(phx_parse(&a, hb, &m));
   CHECK(str_is(m.topic, "phoenix") && str_is(m.event, "heartbeat"));

   arena_release(&a);
   return test_report("phx_json_test");
}
