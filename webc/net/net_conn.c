/* Picks the core's backend for this platform. Define NET_BACKEND_UNIX to use
 * the POSIX backend on Apple systems too (the tests do, to cover it on
 * macOS). */

#if defined(__APPLE__) && !defined(NET_BACKEND_UNIX)
#include "net_conn_apple.c"
#elif defined(_WIN32)
#include "net_conn_win32.c"
#elif defined(__EMSCRIPTEN__)
// Browsers have no sockets: websocket_emscripten.c instead.
#else
#include "net_conn_unix.c"
#endif

#ifndef __EMSCRIPTEN__

/* Shared by every backend */

// Waits for events, ignoring wake-ups. False at the deadline or on error.
static bool wait_for(net_conn *c, int events, int64_t deadline) {
   for (;;) {
      int r = net_conn_wait(c, events, deadline);
      if (r == 0)
         NET_CONN_FAIL(c, NET_ERR_TIMEOUT, "timed out");
      if (r <= 0)
         return false;
      if (r & events)
         return true;
   }
}

bool net_conn_write_all(net_conn *c, const void *buf, size_t n,
                        int64_t deadline) {
   const char *p = buf;
   while (n) {
      long r = net_conn_write(c, p, n);
      if (r == NET_CONN_ERR)
         return false;
      if (r == NET_CONN_AGAIN) {
         if (!wait_for(c, NET_WRITE, deadline))
            return false;
         continue;
      }
      p += r;
      n -= (size_t)r;
   }
   return true;
}

long net_conn_read_some(net_conn *c, void *buf, size_t n, int64_t deadline) {
   for (;;) {
      long r = net_conn_read(c, buf, n);
      if (r != NET_CONN_AGAIN)
         return r;
      if (!wait_for(c, NET_READ, deadline))
         return NET_CONN_ERR;
   }
}

#ifdef NET_CONN_DER_CERTS

static int base64_value(char ch) {
   if (ch >= 'A' && ch <= 'Z')
      return ch - 'A';
   if (ch >= 'a' && ch <= 'z')
      return ch - 'a' + 26;
   if (ch >= '0' && ch <= '9')
      return ch - '0' + 52;
   if (ch == '+')
      return 62;
   if (ch == '/')
      return 63;
   return -1;
}

bool net_pem_next(const char **pem, unsigned char **der, size_t *len) {
   static const char begin[] = "-----BEGIN CERTIFICATE-----";
   static const char end[] = "-----END CERTIFICATE-----";
   const char *b = *pem ? strstr(*pem, begin) : NULL;
   const char *e = b ? strstr(b, end) : NULL;
   if (!e)
      return false;
   b += sizeof(begin) - 1;
   *pem = e + sizeof(end) - 1;
   unsigned char *out = NET_MALLOC((size_t)(e - b) / 4 * 3 + 3);
   if (!out)
      return false;
   size_t n = 0;
   uint32_t acc = 0;
   int bits = 0;
   for (const char *p = b; p < e && *p != '='; p++) {
      int v = base64_value(*p);
      if (v < 0)
         continue; // line breaks
      acc = (acc << 6) | (uint32_t)v;
      bits += 6;
      if (bits >= 8) {
         bits -= 8;
         out[n++] = (unsigned char)(acc >> bits);
      }
   }
   *der = out;
   *len = n;
   return true;
}

#endif

#endif
