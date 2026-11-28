/* webc_phx.h — Phoenix Channels V2 JSON framing, for talking to an Elixir
 * Phoenix server over a WebSocket (websocket_start on
 * "wss://host/socket/websocket?vsn=2.0.0"). Every frame is an array:
 *
 *    [join_ref, ref, topic, event, payload]
 *
 * No I/O and no channel state: the app owns refs, joining and the
 * heartbeat (a "heartbeat" event on topic "phoenix" every ~30 s).
 *
 * Single file, stb-style. Needs webc_json.h. In exactly one C file:
 *
 *    #define WEBC_JSON_IMPLEMENTATION
 *    #define WEBC_PHX_IMPLEMENTATION
 *    #include "webc_phx.h"
 *
 * Receiving, e.g. in a websocket message handler:
 *
 *    phx_msg m;
 *    if (phx_parse(data, len, &m)) {
 *       if (strcmp(m.event, "phx_reply") == 0 &&
 *           strcmp(phx_reply_status(&m), "ok") == 0)
 *          ... json_get(phx_reply_response(&m), "token") ...
 *       phx_msg_free(&m);
 *    }
 *
 * Sending:
 *
 *    json_buf b = {0};
 *    phx_write(&b, "1", "1", "room:lobby", "phx_join", "{}");
 *    if (!b.failed) websocket_send_text(w, b.data, b.len);
 *    json_buf_free(&b);
 */

#ifndef WEBC_PHX_H
#define WEBC_PHX_H

#include "webc_json.h"

typedef struct {
   const char *join_ref; // "" when null
   const char *ref;      // "" when null
   const char *topic;
   const char *event;
   const json *payload; // an object, never NULL after a successful parse
   json *root;          // owns all of the above
} phx_msg;

// Parses one frame. False (and nothing to free) if it isn't a 5-element
// array with string topic and event and an object payload. On success free
// it with phx_msg_free.
bool phx_parse(const char *text, size_t len, phx_msg *out);
void phx_msg_free(phx_msg *m);

// Appends a frame to b. join_ref and ref may be NULL or "" for null. payload
// is raw JSON (an object) written as is; NULL or "" for {}. False if b
// failed (out of memory).
bool phx_write(json_buf *b, const char *join_ref, const char *ref,
               const char *topic, const char *event, const char *payload);

// For a phx_reply: payload.status ("ok" / "error", "" if missing) and
// payload.response (NULL if missing).
const char *phx_reply_status(const phx_msg *m);
const json *phx_reply_response(const phx_msg *m);

#endif // WEBC_PHX_H

#ifdef WEBC_PHX_IMPLEMENTATION
#ifndef WEBC_PHX_IMPLEMENTED
#define WEBC_PHX_IMPLEMENTED

#include <string.h>

static const char *phx_ref_(const json *j) {
   return j && j->type == JSON_STRING ? j->str : "";
}

bool phx_parse(const char *text, size_t len, phx_msg *out) {
   memset(out, 0, sizeof(*out));
   json *j = json_parse(text, len);
   if (!j || j->type != JSON_ARRAY || j->len != 5) {
      json_free(j);
      return false;
   }
   const json *topic = json_at(j, 2), *event = json_at(j, 3),
              *payload = json_at(j, 4);
   if (topic->type != JSON_STRING || event->type != JSON_STRING ||
       payload->type != JSON_OBJECT) {
      json_free(j);
      return false;
   }
   *out = (phx_msg){
       .join_ref = phx_ref_(json_at(j, 0)),
       .ref = phx_ref_(json_at(j, 1)),
       .topic = topic->str,
       .event = event->str,
       .payload = payload,
       .root = j,
   };
   return true;
}

void phx_msg_free(phx_msg *m) {
   json_free(m->root);
   memset(m, 0, sizeof(*m));
}

static void phx_write_ref_(json_buf *b, const char *ref) {
   if (ref && ref[0])
      json_buf_string(b, ref, strlen(ref));
   else
      json_buf_raw(b, "null");
}

bool phx_write(json_buf *b, const char *join_ref, const char *ref,
               const char *topic, const char *event, const char *payload) {
   json_buf_raw(b, "[");
   phx_write_ref_(b, join_ref);
   json_buf_raw(b, ",");
   phx_write_ref_(b, ref);
   json_buf_raw(b, ",");
   json_buf_string(b, topic, strlen(topic));
   json_buf_raw(b, ",");
   json_buf_string(b, event, strlen(event));
   json_buf_raw(b, ",");
   json_buf_raw(b, payload && payload[0] ? payload : "{}");
   json_buf_raw(b, "]");
   return !b->failed;
}

const char *phx_reply_status(const phx_msg *m) {
   return json_str(json_get(m->payload, "status"));
}

const json *phx_reply_response(const phx_msg *m) {
   return json_get(m->payload, "response");
}

#endif // WEBC_PHX_IMPLEMENTED
#endif // WEBC_PHX_IMPLEMENTATION
