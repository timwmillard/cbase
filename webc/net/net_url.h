/* net_url.h — http://, https://, ws:// and wss:// URLs. */

#ifndef NET_URL_H
#define NET_URL_H

#include "net_internal.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum { NET_HTTP, NET_WS } net_scheme;

typedef struct {
   net_scheme scheme;
   bool secure; // https or wss
   bool ipv6;   // host was written as [literal]
   char host[256];
   int port;
   char *path; // path and query, at least "/"; allocated
} net_url;

// 0 on success, -1 for anything that isn't a usable URL of the four schemes
// (or out of memory). On success free it with net_url_free.
NET_INTERNAL int net_url_parse(const char *url, net_url *u);
NET_INTERNAL void net_url_free(net_url *u);
// The Host header value: brackets for IPv6, the port unless it's the default.
// Returns the length, or -1 if it doesn't fit.
NET_INTERNAL int net_url_host_header(const net_url *u, char *out, size_t cap);

// The URL back as a string ("https://host[:port]/path?query"), malloc'd;
// NULL when out of memory.
NET_INTERNAL char *net_url_string(const net_url *u);

// Resolves ref (e.g. a Location header, not NUL-terminated) against base, as
// RFC 3986 section 5: absolute, //host, /path, ?query or a relative path,
// with . and .. segments removed; the fragment is dropped. 0 on success, -1
// if the result isn't a usable URL of base's kind (http or ws). On success
// free *out with net_url_free.
NET_INTERNAL int net_url_resolve(const net_url *base, const char *ref,
                                 size_t ref_len, net_url *out);

// Same scheme, host (case-insensitive) and port.
NET_INTERNAL bool net_url_same_origin(const net_url *a, const net_url *b);

#endif
