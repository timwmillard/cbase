#include "net_url.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool ascii_prefix(const char *s, const char *prefix) {
   for (; *prefix; s++, prefix++) {
      if (tolower((unsigned char)*s) != *prefix)
         return false;
   }
   return true;
}

static bool url_char_ok(char c) {
   return (unsigned char)c > 0x20 && (unsigned char)c != 0x7f;
}

int net_url_parse(const char *url, net_url *u) {
   static const struct {
      const char *prefix;
      net_scheme scheme;
      bool secure;
   } schemes[] = {
       {"https://", NET_HTTP, true},
       {"http://", NET_HTTP, false},
       {"wss://", NET_WS, true},
       {"ws://", NET_WS, false},
   };
   memset(u, 0, sizeof(*u));
   const char *p = NULL;
   for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {
      if (ascii_prefix(url, schemes[i].prefix)) {
         u->scheme = schemes[i].scheme;
         u->secure = schemes[i].secure;
         p = url + strlen(schemes[i].prefix);
         break;
      }
   }
   if (!p)
      return -1;

   const char *host = p, *host_end;
   if (*p == '[') {
      host = ++p;
      while (*p && *p != ']')
         p++;
      if (*p != ']')
         return -1;
      host_end = p++;
      u->ipv6 = true;
   } else {
      while (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#')
         p++;
      host_end = p;
   }
   size_t host_len = (size_t)(host_end - host);
   if (host_len == 0 || host_len >= sizeof(u->host))
      return -1;
   for (const char *c = host; c < host_end; c++) {
      if (!url_char_ok(*c) || *c == '@' || *c == '/')
         return -1;
   }
   memcpy(u->host, host, host_len);

   u->port = u->secure ? 443 : 80;
   if (*p == ':') {
      long port = 0;
      int digits = 0;
      for (p++; *p >= '0' && *p <= '9'; p++, digits++) {
         port = port * 10 + (*p - '0');
         if (port > 65535)
            return -1;
      }
      if (digits == 0 || port == 0)
         return -1;
      u->port = (int)port;
   }
   if (*p && *p != '/' && *p != '?' && *p != '#')
      return -1;

   size_t len = strcspn(p, "#");
   u->path = NET_MALLOC(len + 2);
   if (!u->path)
      return -1;
   size_t n = 0;
   if (*p != '/')
      u->path[n++] = '/';
   for (size_t i = 0; i < len; i++) {
      if (!url_char_ok(p[i])) {
         net_url_free(u);
         return -1;
      }
      u->path[n++] = p[i];
   }
   u->path[n] = '\0';
   return 0;
}

void net_url_free(net_url *u) {
   NET_FREE(u->path);
   u->path = NULL;
}


int net_url_host_header(const net_url *u, char *out, size_t cap) {
   int n;
   const char *open = u->ipv6 ? "[" : "", *close = u->ipv6 ? "]" : "";
   if (u->port == (u->secure ? 443 : 80))
      n = snprintf(out, cap, "%s%s%s", open, u->host, close);
   else
      n = snprintf(out, cap, "%s%s%s:%d", open, u->host, close, u->port);
   return n < 0 || (size_t)n >= cap ? -1 : n;
}

static const char *scheme_name(const net_url *u) {
   return u->scheme == NET_HTTP ? (u->secure ? "https" : "http")
                                : (u->secure ? "wss" : "ws");
}

char *net_url_string(const net_url *u) {
   char host[300];
   if (net_url_host_header(u, host, sizeof(host)) < 0)
      return NULL;
   size_t n = strlen(scheme_name(u)) + 3 + strlen(host) + strlen(u->path) + 1;
   char *out = NET_MALLOC(n);
   if (out)
      snprintf(out, n, "%s://%s%s", scheme_name(u), host, u->path);
   return out;
}

// Removes . and .. segments from the path in p[0..len) (RFC 3986 5.2.4),
// writing a path starting with '/' to out. Returns its length.
static size_t remove_dots(const char *p, size_t len, char *out) {
   size_t n = 0;
   size_t i = 0;
   while (i < len) {
      // One segment: from the '/' at i to the next '/' or the end.
      size_t j = i + 1;
      while (j < len && p[j] != '/')
         j++;
      const char *seg = p + i + 1;
      size_t seg_len = j - i - 1;
      bool last = j >= len;
      if (seg_len == 1 && seg[0] == '.') {
         if (last)
            out[n++] = '/';
      } else if (seg_len == 2 && seg[0] == '.' && seg[1] == '.') {
         while (n > 0 && out[n - 1] != '/')
            n--;
         if (n > 0)
            n--; // the '/' before the removed segment
         if (last)
            out[n++] = '/';
      } else {
         out[n++] = '/';
         memcpy(out + n, seg, seg_len);
         n += seg_len;
      }
      i = j;
   }
   if (n == 0)
      out[n++] = '/';
   return n;
}

static bool path_chars_ok(const char *p, size_t n) {
   for (size_t i = 0; i < n; i++) {
      if (!url_char_ok(p[i]))
         return false;
   }
   return true;
}

// Replaces u->path ("path?query") with its dot segments removed.
static int normalise(net_url *u) {
   size_t len = strlen(u->path);
   const char *q = strchr(u->path, '?');
   size_t only = q ? (size_t)(q - u->path) : len;
   char *out = NET_MALLOC(len + 2);
   if (!out)
      return -1;
   size_t m = remove_dots(u->path, only, out);
   memcpy(out + m, u->path + only, len - only + 1);
   NET_FREE(u->path);
   u->path = out;
   return 0;
}

int net_url_resolve(const net_url *base, const char *ref, size_t ref_len,
                    net_url *out) {
   // Drop the fragment and surrounding whitespace.
   const char *hash = memchr(ref, '#', ref_len);
   if (hash)
      ref_len = (size_t)(hash - ref);
   while (ref_len && (*ref == ' ' || *ref == '\t')) {
      ref++;
      ref_len--;
   }
   while (ref_len && (ref[ref_len - 1] == ' ' || ref[ref_len - 1] == '\t'))
      ref_len--;

   // scheme: or //, then the reference is (nearly) the whole URL.
   size_t k = 0;
   while (k < ref_len && (isalnum((unsigned char)ref[k]) || ref[k] == '+' ||
                          ref[k] == '-' || ref[k] == '.'))
      k++;
   bool has_scheme = k > 0 && k < ref_len && ref[k] == ':' &&
                     isalpha((unsigned char)ref[0]);
   if (has_scheme || (ref_len >= 2 && ref[0] == '/' && ref[1] == '/')) {
      const char *scheme = has_scheme ? "" : scheme_name(base);
      size_t sl = strlen(scheme);
      char *joined = NET_MALLOC(sl + 1 + ref_len + 1);
      if (!joined)
         return -1;
      snprintf(joined, sl + 2, "%s%s", scheme, has_scheme ? "" : ":");
      size_t n = strlen(joined);
      memcpy(joined + n, ref, ref_len);
      joined[n + ref_len] = '\0';
      int rc = net_url_parse(joined, out);
      NET_FREE(joined);
      if (rc != 0)
         return -1;
      if (out->scheme != base->scheme || normalise(out) != 0) {
         net_url_free(out);
         return -1;
      }
      return 0;
   }

   // Same origin: build "path?query", then normalise it.
   if (!path_chars_ok(ref, ref_len))
      return -1;
   const char *bq = strchr(base->path, '?');
   size_t base_len = strlen(base->path);
   size_t base_plen = bq ? (size_t)(bq - base->path) : base_len;
   char *path = NET_MALLOC(base_len + ref_len + 2);
   if (!path)
      return -1;
   size_t n;
   if (ref_len == 0) {
      memcpy(path, base->path, base_len);
      n = base_len;
   } else if (ref[0] == '?') {
      memcpy(path, base->path, base_plen);
      memcpy(path + base_plen, ref, ref_len);
      n = base_plen + ref_len;
   } else if (ref[0] == '/') {
      memcpy(path, ref, ref_len);
      n = ref_len;
   } else {
      size_t dir = base_plen;
      while (dir > 0 && base->path[dir - 1] != '/')
         dir--;
      memcpy(path, base->path, dir);
      memcpy(path + dir, ref, ref_len);
      n = dir + ref_len;
   }
   path[n] = '\0';
   *out = *base;
   out->path = path;
   if (normalise(out) != 0) {
      net_url_free(out);
      return -1;
   }
   return 0;
}

bool net_url_same_origin(const net_url *a, const net_url *b) {
   if (a->scheme != b->scheme || a->secure != b->secure || a->port != b->port)
      return false;
   for (size_t i = 0;; i++) {
      if (tolower((unsigned char)a->host[i]) !=
          tolower((unsigned char)b->host[i]))
         return false;
      if (!a->host[i])
         return true;
   }
}

size_t net_url_encode(const char *in, size_t len, char *out, size_t cap) {
   static const char hex[] = "0123456789ABCDEF";
   size_t n = 0;
   for (size_t i = 0; i < len; i++) {
      unsigned char ch = (unsigned char)in[i];
      char enc[3] = {(char)ch, 0, 0};
      size_t k = 1;
      if (!isalnum(ch) || ch >= 0x80) {
         if (ch != '-' && ch != '.' && ch != '_' && ch != '~') {
            enc[0] = '%';
            enc[1] = hex[ch >> 4];
            enc[2] = hex[ch & 15];
            k = 3;
         }
      }
      for (size_t j = 0; j < k; j++, n++) {
         if (n + 1 < cap)
            out[n] = enc[j];
      }
   }
   if (cap)
      out[n < cap ? n : cap - 1] = '\0';
   return n;
}
