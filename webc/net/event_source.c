#include "net.h"
#include "net_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_MAX (1u << 20)

void event_source_init(event_source_parser *p, const event_source_desc *desc) {
   event_source_desc o = desc ? *desc : (event_source_desc){0};
   memset(p, 0, sizeof(*p));
   p->on_event = o.on_event;
   p->user_data = o.user_data;
   p->max = o.max ? o.max : DEFAULT_MAX;
   p->last_id = "";
   p->retry_ms = -1;
}

void event_source_free(event_source_parser *p) {
   NET_FREE(p->line);
   NET_FREE(p->data);
   NET_FREE(p->id_buf);
   memset(p, 0, sizeof(*p));
}

static bool event_source_reserve(char **buf, size_t *cap, size_t need) {
   if (need <= *cap)
      return true;
   size_t n = *cap ? *cap : 256;
   while (n < need)
      n *= 2;
   char *b = NET_REALLOC(*buf, n);
   if (!b)
      return false;
   *buf = b;
   *cap = n;
   return true;
}

static bool line_done(event_source_parser *p) {
   const char *line = p->line;
   size_t len = p->line_len;
   p->line_len = 0;

   if (len == 0) {
      // A blank line dispatches the event, if it has data.
      if (p->data_len) {
         p->data_len--; // the last data line's "\n"
         p->data[p->data_len] = '\0';
         event_source_event ev = {
             .type = p->event[0] ? p->event : "message",
             .id = p->last_id,
             .data = p->data,
             .len = p->data_len,
         };
         if (p->on_event)
            p->on_event(p, &ev, p->user_data);
      }
      p->data_len = 0;
      p->event[0] = '\0';
      return true;
   }
   if (line[0] == ':')
      return true; // a comment, e.g. a keep-alive

   const char *colon = memchr(line, ':', len);
   size_t name_len = colon ? (size_t)(colon - line) : len;
   const char *value = colon ? colon + 1 : line + len;
   if (value < line + len && *value == ' ')
      value++;
   size_t value_len = (size_t)(line + len - value);

   if (name_len == 4 && memcmp(line, "data", 4) == 0) {
      if (p->data_len + value_len + 1 > p->max ||
          !event_source_reserve(&p->data, &p->data_cap,
                                p->data_len + value_len + 2))
         return false;
      memcpy(p->data + p->data_len, value, value_len);
      p->data_len += value_len;
      p->data[p->data_len++] = '\n';
   } else if (name_len == 5 && memcmp(line, "event", 5) == 0) {
      snprintf(p->event, sizeof(p->event), "%.*s", (int)value_len, value);
   } else if (name_len == 2 && memcmp(line, "id", 2) == 0) {
      // An id with a NUL in it is ignored (the spec's rule).
      if (!memchr(value, '\0', value_len)) {
         if (!event_source_reserve(&p->id_buf, &p->id_cap, value_len + 1))
            return false;
         memcpy(p->id_buf, value, value_len);
         p->id_buf[value_len] = '\0';
         p->last_id = p->id_buf;
      }
   } else if (name_len == 5 && memcmp(line, "retry", 5) == 0) {
      long ms = 0;
      size_t i = 0;
      while (i < value_len && value[i] >= '0' && value[i] <= '9' &&
             ms < 100000000)
         ms = ms * 10 + (value[i++] - '0');
      if (value_len && i == value_len)
         p->retry_ms = (int)ms; // only ASCII digits count
   }
   return true;
}

bool event_source_feed(event_source_parser *p, const char *in, size_t len) {
   for (size_t i = 0; i < len; i++) {
      char c = in[i];
      if (p->after_cr) {
         p->after_cr = false;
         if (c == '\n')
            continue;
      }
      if (c == '\r' || c == '\n') {
         p->after_cr = c == '\r';
         if (!line_done(p))
            return false;
         continue;
      }
      // Take the rest of the line in one go.
      size_t end = i;
      while (end < len && in[end] != '\r' && in[end] != '\n')
         end++;
      size_t n = end - i;
      if (p->line_len + n > p->max ||
          !event_source_reserve(&p->line, &p->line_cap, p->line_len + n))
         return false;
      memcpy(p->line + p->line_len, in + i, n);
      p->line_len += n;
      i = end - 1;
   }
   return true;
}
