/* net_internal.h — NET_INTERNAL marks the functions the net/ sources share
 * with each other but not with apps.
 *
 * In the multi-file build it is empty, so they are ordinary extern functions
 * and the tests can reach the protocol code. webc.h defines it as static
 * first (net/webc_preamble.h): a later definition without a storage class
 * takes the internal linkage of that declaration, so the generated header
 * exports only the API in net.h.
 */

#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H

#ifndef NET_INTERNAL
#define NET_INTERNAL
#endif

// The allocator. Define all of NET_MALLOC, NET_REALLOC and NET_FREE (with
// WEBC_IMPLEMENTATION) to use your own; NET_FREE(NULL) must be a no-op.
// Memory the OS or a library hands out (getaddrinfo, libssl) keeps its own.
#include <stdlib.h>
#include <string.h>
#ifndef NET_MALLOC
#define NET_MALLOC(n)     malloc(n)
#define NET_REALLOC(p, n) realloc(p, n)
#define NET_FREE(p)       free(p)
#define NET_CALLOC(n, s)  calloc(n, s)
#else
static inline void *net_calloc_(size_t n, size_t size) {
   if (size && n > (size_t)-1 / size)
      return NULL;
   void *p = NET_MALLOC(n * size);
   if (p)
      memset(p, 0, n * size);
   return p;
}
#define NET_CALLOC(n, s) net_calloc_(n, s)
#endif

#endif
