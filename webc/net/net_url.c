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

   size_t n = 0;
   if (*p != '/')
      u->path[n++] = '/';
   for (; *p && *p != '#'; p++) {
      if (!url_char_ok(*p) || n + 1 >= sizeof(u->path))
         return -1;
      u->path[n++] = *p;
   }
   u->path[n] = '\0';
   return 0;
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

int net_url_format(const net_url *u, char *out, size_t cap) {
   const char *scheme = u->scheme == NET_HTTP ? (u->secure ? "https" : "http")
                                              : (u->secure ? "wss" : "ws");
   char host[300];
   if (net_url_host_header(u, host, sizeof(host)) < 0)
      return -1;
   int n = snprintf(out, cap, "%s://%s%s", scheme, host, u->path);
   return n < 0 || (size_t)n >= cap ? -1 : n;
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

   char origin[320];
   if (net_url_format(base, origin, sizeof(origin)) < 0)
      return -1;
   size_t origin_len = strlen(origin) - strlen(base->path);

   // scheme: or //, then the whole reference is (nearly) the URL.
   size_t k = 0;
   while (k < ref_len && (isalnum((unsigned char)ref[k]) || ref[k] == '+' ||
                          ref[k] == '-' || ref[k] == '.'))
      k++;
   bool has_scheme = k > 0 && k < ref_len && ref[k] == ':' &&
                     isalpha((unsigned char)ref[0]);

   size_t path_cap = sizeof(out->path);
   size_t cap = origin_len + 2 * path_cap + ref_len + 16;
   char *joined = malloc(cap), *path = malloc(cap);
   if (!joined || !path) {
      free(joined);
      free(path);
      return -1;
   }
   int rc = -1;
   size_t n = 0;
   if (has_scheme || (ref_len >= 2 && ref[0] == '/' && ref[1] == '/')) {
      if (!has_scheme) {
         size_t s = (size_t)(strchr(origin, ':') - origin) + 1;
         memcpy(joined, origin, s);
         n = s;
      }
      memcpy(joined + n, ref, ref_len);
      n += ref_len;
      joined[n] = '\0';
      net_url tmp;
      if (net_url_parse(joined, &tmp) != 0 || tmp.scheme != base->scheme)
         goto out;
      // Normalise the path's dot segments too.
      *out = tmp;
      const char *q = strchr(tmp.path, '?');
      size_t plen = q ? (size_t)(q - tmp.path) : strlen(tmp.path);
      size_t m = remove_dots(tmp.path, plen, path);
      int w = snprintf(out->path, path_cap, "%.*s%s", (int)m, path, q ? q : "");
      rc = w < 0 || (size_t)w >= path_cap ? -1 : 0;
      goto out;
   }

   // Same origin: build the path (with query), then normalise.
   const char *bq = strchr(base->path, '?');
   size_t base_plen = bq ? (size_t)(bq - base->path) : strlen(base->path);
   size_t plen;
   if (ref_len == 0) {
      memcpy(joined, base->path, strlen(base->path) + 1);
      plen = strlen(joined);
   } else if (ref[0] == '?') {
      memcpy(joined, base->path, base_plen);
      memcpy(joined + base_plen, ref, ref_len);
      plen = base_plen + ref_len;
   } else if (ref[0] == '/') {
      memcpy(joined, ref, ref_len);
      plen = ref_len;
   } else {
      size_t dir = base_plen;
      while (dir > 0 && base->path[dir - 1] != '/')
         dir--;
      memcpy(joined, base->path, dir);
      memcpy(joined + dir, ref, ref_len);
      plen = dir + ref_len;
   }
   joined[plen] = '\0';
   const char *q = strchr(joined, '?');
   size_t only = q ? (size_t)(q - joined) : plen;
   size_t m = remove_dots(joined, only, path);
   size_t qlen = plen - only;
   if (m + qlen + 1 > path_cap)
      goto out;
   for (size_t i = 0; i < qlen; i++) {
      if ((unsigned char)joined[only + i] <= 0x20 ||
          (unsigned char)joined[only + i] == 0x7f)
         goto out;
   }
   for (size_t i = 0; i < m; i++) {
      if ((unsigned char)path[i] <= 0x20 || (unsigned char)path[i] == 0x7f)
         goto out;
   }
   *out = *base;
   memcpy(out->path, path, m);
   memcpy(out->path + m, joined + only, qlen);
   out->path[m + qlen] = '\0';
   rc = 0;
out:
   free(joined);
   free(path);
   return rc;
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
