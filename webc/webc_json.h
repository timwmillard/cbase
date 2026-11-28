/* webc_json.h — a small JSON parser and writer for API responses and
 * WebSocket messages. Objects, arrays, strings (escapes and \u surrogates),
 * numbers, true / false / null. No dependencies beyond libc.
 *
 * Single file, stb-style. In exactly one C file:
 *
 *    #define WEBC_JSON_IMPLEMENTATION
 *    #include "webc_json.h"
 *
 * Reading:
 *
 *    json *root = json_parse(text, len);
 *    if (root) {
 *       const json *err = json_get(root, "error");
 *       const char *msg = json_str(json_get(err, "message"));
 *       double n = json_num(json_at(json_get(root, "items"), 0), 0);
 *       json_free(root);
 *    }
 *
 * Writing, into a growable buffer (zero-initialise it):
 *
 *    json_buf b = {0};
 *    json_buf_raw(&b, "{\"name\":");
 *    json_buf_string(&b, name, strlen(name));
 *    json_buf_raw(&b, "}");
 *    if (!b.failed) websocket_send_text(w, b.data, b.len);
 *    json_buf_free(&b);
 *
 * Numbers are read and written with '.' whatever the C locale is.
 */

#ifndef WEBC_JSON_H
#define WEBC_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
   JSON_NULL,
   JSON_BOOL,
   JSON_NUMBER,
   JSON_STRING,
   JSON_ARRAY,
   JSON_OBJECT,
} json_type;

typedef struct json json;
struct json {
   json_type type;
   bool boolean;  // JSON_BOOL
   double number; // JSON_NUMBER
   char *str;     // JSON_STRING: decoded UTF-8, NUL-terminated (never NULL)
   size_t str_len;
   json *items; // JSON_ARRAY items, JSON_OBJECT values
   json *keys;  // JSON_OBJECT keys, each a JSON_STRING
   size_t len;  // number of items (and keys)
};

// Parses all of text (len bytes, need not be NUL-terminated). NULL if it
// isn't valid JSON, nests deeper than 64, or memory runs out. The tree owns
// copies of everything; free it with json_free.
json *json_parse(const char *text, size_t len);
void json_free(json *root);

// Lookups take NULL and the wrong type, so they chain:
//    json_str(json_get(json_get(j, "error"), "message"))

// The member key (NUL-terminated) of an object, or NULL. The first one wins
// if a key repeats.
const json *json_get(const json *j, const char *key);
// Item i of an array, or NULL.
const json *json_at(const json *j, size_t i);
// j's string, or "" if j isn't one. Its length is j->str_len.
const char *json_str(const json *j);
// j's number, or fallback if j isn't one.
double json_num(const json *j, double fallback);
// j's number truncated to an integer, or fallback if j isn't a number or
// doesn't fit.
long long json_int(const json *j, long long fallback);
// True only for JSON true.
bool json_bool(const json *j);

// A growable output buffer. Zero-initialise it. data is NUL-terminated once
// anything was written. After an allocation fails, failed is set and further
// writes do nothing.
typedef struct {
   char *data;
   size_t len, cap;
   bool failed;
} json_buf;

// Appends s (NUL-terminated) as is: punctuation, keys you trust, raw JSON.
void json_buf_raw(json_buf *b, const char *s);
// Appends len bytes as is.
void json_buf_rawn(json_buf *b, const char *s, size_t len);
// Appends s as a JSON string literal, quotes included.
void json_buf_string(json_buf *b, const char *s, size_t len);
// Appends a number; NaN and infinities become null.
void json_buf_number(json_buf *b, double v);
void json_buf_free(json_buf *b);

#endif // WEBC_JSON_H

#ifdef WEBC_JSON_IMPLEMENTATION
#ifndef WEBC_JSON_IMPLEMENTED
#define WEBC_JSON_IMPLEMENTED

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSON_MAX_DEPTH 64

/* Writer */

static bool json_buf_reserve_(json_buf *b, size_t more) {
   if (b->failed)
      return false;
   if (b->len + more + 1 <= b->cap)
      return true;
   size_t cap = b->cap ? b->cap * 2 : 64;
   while (cap < b->len + more + 1)
      cap *= 2;
   char *p = realloc(b->data, cap);
   if (!p) {
      b->failed = true;
      return false;
   }
   b->data = p;
   b->cap = cap;
   return true;
}

void json_buf_rawn(json_buf *b, const char *s, size_t len) {
   if (!json_buf_reserve_(b, len))
      return;
   if (len)
      memcpy(b->data + b->len, s, len);
   b->len += len;
   b->data[b->len] = '\0';
}

void json_buf_raw(json_buf *b, const char *s) {
   json_buf_rawn(b, s, strlen(s));
}

static void json_buf_push_(json_buf *b, char c) {
   json_buf_rawn(b, &c, 1);
}

void json_buf_string(json_buf *b, const char *s, size_t len) {
   json_buf_push_(b, '"');
   size_t run = 0; // start of the bytes not yet copied
   for (size_t i = 0; i < len; i++) {
      unsigned char c = (unsigned char)s[i];
      const char *esc = NULL;
      char u[8];
      switch (c) {
      case '"': esc = "\\\""; break;
      case '\\': esc = "\\\\"; break;
      case '\b': esc = "\\b"; break;
      case '\f': esc = "\\f"; break;
      case '\n': esc = "\\n"; break;
      case '\r': esc = "\\r"; break;
      case '\t': esc = "\\t"; break;
      default:
         if (c < 0x20) {
            snprintf(u, sizeof(u), "\\u%04x", c);
            esc = u;
         }
      }
      if (esc) {
         json_buf_rawn(b, s + run, i - run);
         json_buf_raw(b, esc);
         run = i + 1;
      }
   }
   json_buf_rawn(b, s + run, len - run);
   json_buf_push_(b, '"');
}

// The C locale's decimal point, which strtod and printf use.
static char json_decimal_point_(void) {
   const char *dp = localeconv()->decimal_point;
   return dp && dp[0] ? dp[0] : '.';
}

void json_buf_number(json_buf *b, double v) {
   if (isnan(v) || isinf(v)) {
      json_buf_raw(b, "null");
      return;
   }
   char tmp[32];
   // Integers print as integers; others with enough digits to round-trip.
   if (v == floor(v) && fabs(v) < 1e15)
      snprintf(tmp, sizeof(tmp), "%.0f", v);
   else
      snprintf(tmp, sizeof(tmp), "%.17g", v);
   char dp = json_decimal_point_();
   if (dp != '.')
      for (char *p = tmp; *p; p++)
         if (*p == dp)
            *p = '.';
   json_buf_raw(b, tmp);
}

void json_buf_free(json_buf *b) {
   free(b->data);
   *b = (json_buf){0};
}

/* Parser. Every json it fills is freeable at any point (fields are NULL or
 * owned), so a failure anywhere is cleaned up by freeing from the root. */

typedef struct {
   const char *p, *end;
   int depth;
} json_parser_;

static void json_free_value_(json *v) {
   free(v->str);
   for (size_t i = 0; i < v->len; i++) {
      if (v->items)
         json_free_value_(&v->items[i]);
      if (v->keys)
         json_free_value_(&v->keys[i]);
   }
   free(v->items);
   free(v->keys);
}

void json_free(json *root) {
   if (!root)
      return;
   json_free_value_(root);
   free(root);
}

static void json_skip_space_(json_parser_ *ps) {
   while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' ||
                              *ps->p == '\n' || *ps->p == '\r'))
      ps->p++;
}

static bool json_literal_(json_parser_ *ps, const char *word) {
   size_t n = strlen(word);
   if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0)
      return false;
   ps->p += n;
   return true;
}

static int json_hex4_(const char *p) {
   int v = 0;
   for (int i = 0; i < 4; i++) {
      char c = p[i];
      int d = c >= '0' && c <= '9'   ? c - '0'
              : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                     : -1;
      if (d < 0)
         return -1;
      v = v * 16 + d;
   }
   return v;
}

static void json_push_utf8_(json_buf *b, unsigned cp) {
   char u[4];
   size_t n;
   if (cp < 0x80) {
      u[0] = (char)cp;
      n = 1;
   } else if (cp < 0x800) {
      u[0] = (char)(0xC0 | (cp >> 6));
      u[1] = (char)(0x80 | (cp & 0x3F));
      n = 2;
   } else if (cp < 0x10000) {
      u[0] = (char)(0xE0 | (cp >> 12));
      u[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
      u[2] = (char)(0x80 | (cp & 0x3F));
      n = 3;
   } else {
      u[0] = (char)(0xF0 | (cp >> 18));
      u[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
      u[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
      u[3] = (char)(0x80 | (cp & 0x3F));
      n = 4;
   }
   json_buf_rawn(b, u, n);
}

// At the opening quote. Decodes into out->str / out->str_len.
static bool json_parse_string_(json_parser_ *ps, json *out) {
   out->type = JSON_STRING;
   ps->p++;
   json_buf sb = {0};
   json_buf_rawn(&sb, "", 0); // so an empty string is "" rather than NULL
   while (ps->p < ps->end && *ps->p != '"') {
      unsigned char c = (unsigned char)*ps->p;
      if (c < 0x20)
         goto fail;
      if (c != '\\') {
         // Copy the run up to the next quote or escape in one go.
         const char *run = ps->p;
         while (ps->p < ps->end && *ps->p != '"' && *ps->p != '\\' &&
                (unsigned char)*ps->p >= 0x20)
            ps->p++;
         json_buf_rawn(&sb, run, (size_t)(ps->p - run));
         continue;
      }
      if (ps->end - ps->p < 2)
         goto fail;
      char e = ps->p[1];
      ps->p += 2;
      switch (e) {
      case '"':
      case '\\':
      case '/': json_buf_push_(&sb, e); break;
      case 'b': json_buf_push_(&sb, '\b'); break;
      case 'f': json_buf_push_(&sb, '\f'); break;
      case 'n': json_buf_push_(&sb, '\n'); break;
      case 'r': json_buf_push_(&sb, '\r'); break;
      case 't': json_buf_push_(&sb, '\t'); break;
      case 'u': {
         if (ps->end - ps->p < 4)
            goto fail;
         int cp = json_hex4_(ps->p);
         if (cp < 0)
            goto fail;
         ps->p += 4;
         if (cp >= 0xD800 && cp <= 0xDBFF && ps->end - ps->p >= 6 &&
             ps->p[0] == '\\' && ps->p[1] == 'u') {
            int lo = json_hex4_(ps->p + 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
               cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
               ps->p += 6;
            }
         }
         if (cp >= 0xD800 && cp <= 0xDFFF)
            cp = 0xFFFD; // a lone surrogate
         json_push_utf8_(&sb, (unsigned)cp);
         break;
      }
      default:
         goto fail;
      }
   }
   if (ps->p >= ps->end || sb.failed)
      goto fail;
   ps->p++;
   out->str = sb.data;
   out->str_len = sb.len;
   return true;
fail:
   json_buf_free(&sb);
   return false;
}

static bool json_parse_number_(json_parser_ *ps, double *out) {
   const char *start = ps->p;
   if (ps->p < ps->end && *ps->p == '-')
      ps->p++;
   if (ps->p >= ps->end || !(*ps->p >= '0' && *ps->p <= '9'))
      return false;
   while (ps->p < ps->end &&
          ((*ps->p >= '0' && *ps->p <= '9') || *ps->p == '.' ||
           *ps->p == 'e' || *ps->p == 'E' || *ps->p == '+' || *ps->p == '-'))
      ps->p++;
   char buf[64];
   size_t n = (size_t)(ps->p - start);
   if (n >= sizeof(buf))
      return false;
   memcpy(buf, start, n);
   buf[n] = '\0';
   char dp = json_decimal_point_();
   if (dp != '.') {
      char *dot = strchr(buf, '.');
      if (dot)
         *dot = dp;
   }
   char *end;
   *out = strtod(buf, &end);
   return end == buf + n;
}

static bool json_parse_value_(json_parser_ *ps, json *out);

// Grows out->items (and out->keys for an object) to hold one more.
static bool json_grow_(json *out, size_t *cap, bool with_keys) {
   if (out->len < *cap)
      return true;
   size_t n = *cap ? *cap * 2 : 4;
   json *items = realloc(out->items, n * sizeof(json));
   if (!items)
      return false;
   out->items = items;
   if (with_keys) {
      json *keys = realloc(out->keys, n * sizeof(json));
      if (!keys)
         return false;
      out->keys = keys;
   }
   *cap = n;
   return true;
}

static bool json_parse_array_(json_parser_ *ps, json *out) {
   out->type = JSON_ARRAY;
   ps->p++;
   size_t cap = 0;
   json_skip_space_(ps);
   if (ps->p < ps->end && *ps->p == ']') {
      ps->p++;
      return true;
   }
   for (;;) {
      json item = {0};
      if (!json_parse_value_(ps, &item) || !json_grow_(out, &cap, false)) {
         json_free_value_(&item);
         return false;
      }
      out->items[out->len++] = item;
      json_skip_space_(ps);
      if (ps->p < ps->end && *ps->p == ',') {
         ps->p++;
         continue;
      }
      if (ps->p < ps->end && *ps->p == ']') {
         ps->p++;
         return true;
      }
      return false;
   }
}

static bool json_parse_object_(json_parser_ *ps, json *out) {
   out->type = JSON_OBJECT;
   ps->p++;
   size_t cap = 0;
   json_skip_space_(ps);
   if (ps->p < ps->end && *ps->p == '}') {
      ps->p++;
      return true;
   }
   for (;;) {
      json key = {0}, value = {0};
      json_skip_space_(ps);
      bool ok = ps->p < ps->end && *ps->p == '"' &&
                json_parse_string_(ps, &key);
      if (ok) {
         json_skip_space_(ps);
         ok = ps->p < ps->end && *ps->p == ':';
      }
      if (ok) {
         ps->p++;
         ok = json_parse_value_(ps, &value) && json_grow_(out, &cap, true);
      }
      if (!ok) {
         json_free_value_(&key);
         json_free_value_(&value);
         return false;
      }
      out->keys[out->len] = key;
      out->items[out->len] = value;
      out->len++;
      json_skip_space_(ps);
      if (ps->p < ps->end && *ps->p == ',') {
         ps->p++;
         continue;
      }
      if (ps->p < ps->end && *ps->p == '}') {
         ps->p++;
         return true;
      }
      return false;
   }
}

static bool json_parse_value_(json_parser_ *ps, json *out) {
   json_skip_space_(ps);
   if (ps->p >= ps->end)
      return false;
   switch (*ps->p) {
   case '{':
   case '[': {
      if (++ps->depth > JSON_MAX_DEPTH)
         return false;
      bool ok = *ps->p == '{' ? json_parse_object_(ps, out)
                              : json_parse_array_(ps, out);
      ps->depth--;
      return ok;
   }
   case '"':
      return json_parse_string_(ps, out);
   case 't':
      out->type = JSON_BOOL;
      out->boolean = true;
      return json_literal_(ps, "true");
   case 'f':
      out->type = JSON_BOOL;
      return json_literal_(ps, "false");
   case 'n':
      out->type = JSON_NULL;
      return json_literal_(ps, "null");
   default:
      out->type = JSON_NUMBER;
      return json_parse_number_(ps, &out->number);
   }
}

json *json_parse(const char *text, size_t len) {
   if (!text)
      return NULL;
   json_parser_ ps = {text, text + len, 0};
   json *root = calloc(1, sizeof(*root));
   if (!root)
      return NULL;
   if (!json_parse_value_(&ps, root)) {
      json_free(root);
      return NULL;
   }
   json_skip_space_(&ps);
   if (ps.p != ps.end) {
      json_free(root);
      return NULL;
   }
   return root;
}

/* Lookups */

const json *json_get(const json *j, const char *key) {
   if (!j || j->type != JSON_OBJECT || !key)
      return NULL;
   size_t n = strlen(key);
   for (size_t i = 0; i < j->len; i++) {
      const json *k = &j->keys[i];
      if (k->str_len == n && memcmp(k->str, key, n) == 0)
         return &j->items[i];
   }
   return NULL;
}

const json *json_at(const json *j, size_t i) {
   if (!j || j->type != JSON_ARRAY || i >= j->len)
      return NULL;
   return &j->items[i];
}

const char *json_str(const json *j) {
   return j && j->type == JSON_STRING ? j->str : "";
}

double json_num(const json *j, double fallback) {
   return j && j->type == JSON_NUMBER ? j->number : fallback;
}

long long json_int(const json *j, long long fallback) {
   if (!j || j->type != JSON_NUMBER || isnan(j->number) ||
       j->number >= 9223372036854775807.0 || j->number < -9223372036854775807.0)
      return fallback;
   return (long long)j->number;
}

bool json_bool(const json *j) {
   return j && j->type == JSON_BOOL && j->boolean;
}

#endif // WEBC_JSON_IMPLEMENTED
#endif // WEBC_JSON_IMPLEMENTATION
