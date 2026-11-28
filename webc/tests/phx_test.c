#define WEBC_JSON_IMPLEMENTATION
#define WEBC_PHX_IMPLEMENTATION
#include "webc_phx.h"

#include <string.h>

#include "test.h"

static bool parse(const char *s, phx_msg *m) {
   return phx_parse(s, strlen(s), m);
}

int main(void) {
   phx_msg m;
   CHECK(parse("[\"1\",\"2\",\"room:abc\",\"phx_reply\","
               "{\"status\":\"ok\",\"response\":{\"you\":\"p1\"}}]",
               &m));
   CHECK(strcmp(m.join_ref, "1") == 0 && strcmp(m.ref, "2") == 0);
   CHECK(strcmp(m.topic, "room:abc") == 0);
   CHECK(strcmp(m.event, "phx_reply") == 0);
   CHECK(strcmp(phx_reply_status(&m), "ok") == 0);
   CHECK(strcmp(json_str(json_get(phx_reply_response(&m), "you")), "p1") == 0);
   phx_msg_free(&m);
   CHECK(m.root == NULL);

   // A broadcast: null refs, and no status or response.
   CHECK(parse("[null,null,\"room:abc\",\"state\",{\"round\":2}]", &m));
   CHECK(strcmp(m.join_ref, "") == 0 && strcmp(m.ref, "") == 0);
   CHECK(json_int(json_get(m.payload, "round"), 0) == 2);
   CHECK(strcmp(phx_reply_status(&m), "") == 0);
   CHECK(phx_reply_response(&m) == NULL);
   phx_msg_free(&m);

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
   for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
      CHECK(!parse(bad[i], &m));
      CHECK(m.root == NULL);
   }

   json_buf b = {0};
   CHECK(phx_write(&b, "1", "3", "room:a\"b", "phx_join", "{\"name\":\"x\"}"));
   CHECK(strcmp(b.data, "[\"1\",\"3\",\"room:a\\\"b\",\"phx_join\","
                        "{\"name\":\"x\"}]") == 0);
   json_buf_free(&b);
   CHECK(phx_write(&b, NULL, "", "phoenix", "heartbeat", NULL));
   CHECK(strcmp(b.data, "[null,null,\"phoenix\",\"heartbeat\",{}]") == 0);

   // Round trip.
   CHECK(phx_parse(b.data, b.len, &m));
   CHECK(strcmp(m.topic, "phoenix") == 0 && strcmp(m.event, "heartbeat") == 0);
   phx_msg_free(&m);
   json_buf_free(&b);

   return test_report("phx_test");
}
