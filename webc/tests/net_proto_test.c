#define WEBC_IMPLEMENTATION
#include "webc.h"

// The implementation's internal constants stay inside it.
#if defined(DEFAULT_MAX) || defined(READ_SIZE) || defined(SEND_LIMIT) ||     \
    defined(NET_DEFAULT_MAX) || defined(NET_READ_SIZE) ||                    \
    defined(NET_POOL_IDLE_MS) || defined(NET_TLS_FLAGS)
#error "webc.h left an internal macro defined"
#endif

#include <stdio.h>
#include <stdlib.h>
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

static void hex(const uint8_t *b, size_t n, char *out) {
   for (size_t i = 0; i < n; i++)
      snprintf(out + i * 2, 3, "%02x", b[i]);
}

// net_url_parse for URLs a test parses one after another into the same
// variable: their paths are freed at the end, for leak checkers.
static char *kept[64];
static size_t n_kept;

static int parse_kept(const char *url, net_url *u) {
   int rc = net_url_parse(url, u);
   if (rc == 0 && n_kept < sizeof(kept) / sizeof(kept[0]))
      kept[n_kept++] = u->path;
   return rc;
}

static void free_kept(void) {
   for (size_t i = 0; i < n_kept; i++)
      free(kept[i]);
   n_kept = 0;
}

// Resolves ref against base and checks the formatted result (NULL: fails).
static void check_resolve(const char *base, const char *ref, const char *want) {
   net_url b, u;
   CHECK(net_url_parse(base, &b) == 0);
   int rc = net_url_resolve(&b, ref, strlen(ref), &u);
   char got[4096] = "";
   if (rc == 0) {
      char *str = net_url_string(&u);
      snprintf(got, sizeof(got), "%s", str);
      free(str);
      net_url_free(&u);
   }
   if (want ? rc != 0 || strcmp(got, want) != 0 : rc == 0) {
      fprintf(stderr, "resolve(%s, %s) = %s, want %s\n", base, ref,
              rc == 0 ? got : "(fail)", want ? want : "(fail)");
      failures++;
   }
   net_url_free(&b);
}

// Paths have no fixed limit (long GET query strings).
static void test_long_url(void) {
   enum { N = 20000 };
   char *url = malloc(N + 64);
   int n = snprintf(url, 64, "https://example.com/search?q=");
   memset(url + n, 'a', N);
   url[n + N] = '\0';
   net_url u;
   CHECK(net_url_parse(url, &u) == 0);
   CHECK(strlen(u.path) == N + 10);
   size_t cap = N + 1024;
   char *req = malloc(cap);
   CHECK(http_build_request(req, cap, "GET", &u, NULL, false, 0) > N);
   net_url r;
   CHECK(net_url_resolve(&u, "?b=1", 4, &r) == 0);
   CHECK(strcmp(r.path, "/search?b=1") == 0);
   net_url_free(&r);
   net_url_free(&u);
   free(req);
   free(url);
}

static void test_url_encode(void) {
   char out[64];
   CHECK(net_url_encode("a b&c=d/é~-._", 14, out, sizeof(out)) == 26);
   CHECK(strcmp(out, "a%20b%26c%3Dd%2F%C3%A9~-._") == 0);
   CHECK(net_url_encode("", 0, out, sizeof(out)) == 0 && out[0] == '\0');
   // Too small: truncated and terminated, the full length returned.
   CHECK(net_url_encode("a b", 3, out, 4) == 5 && strcmp(out, "a%2") == 0);
   CHECK(net_url_encode("a b", 3, NULL, 0) == 5);
   CHECK(net_url_encode("\0\xff", 2, out, sizeof(out)) == 6);
   CHECK(strcmp(out, "%00%FF") == 0);
}

static void test_url_resolve(void) {
   const char *b = "http://a.com/b/c/d;p?q";
   // RFC 3986 5.4.1, the ones that apply to http
   check_resolve(b, "g", "http://a.com/b/c/g");
   check_resolve(b, "./g", "http://a.com/b/c/g");
   check_resolve(b, "g/", "http://a.com/b/c/g/");
   check_resolve(b, "/g", "http://a.com/g");
   check_resolve(b, "//g", "http://g/");
   check_resolve(b, "?y", "http://a.com/b/c/d;p?y");
   check_resolve(b, "g?y", "http://a.com/b/c/g?y");
   check_resolve(b, "#s", "http://a.com/b/c/d;p?q");
   check_resolve(b, "g#s", "http://a.com/b/c/g");
   check_resolve(b, "", "http://a.com/b/c/d;p?q");
   check_resolve(b, ".", "http://a.com/b/c/");
   check_resolve(b, "./", "http://a.com/b/c/");
   check_resolve(b, "..", "http://a.com/b/");
   check_resolve(b, "../", "http://a.com/b/");
   check_resolve(b, "../g", "http://a.com/b/g");
   check_resolve(b, "../..", "http://a.com/");
   check_resolve(b, "../../g", "http://a.com/g");
   check_resolve(b, "../../../g", "http://a.com/g");
   check_resolve(b, "/./g", "http://a.com/g");
   check_resolve(b, "/../g", "http://a.com/g");
   check_resolve(b, "g.", "http://a.com/b/c/g.");
   check_resolve(b, "..g", "http://a.com/b/c/..g");
   check_resolve(b, "./../g", "http://a.com/b/g");
   check_resolve(b, "g/./h", "http://a.com/b/c/g/h");
   check_resolve(b, "g/../h", "http://a.com/b/c/h");
   check_resolve(b, "g?y/./x", "http://a.com/b/c/g?y/./x");
   // Absolute
   check_resolve(b, "https://x.org:8443/a/../b?c", "https://x.org:8443/b?c");
   check_resolve("https://a.com/", "//cdn.a.com/x", "https://cdn.a.com/x");
   check_resolve(b, " /padded ", "http://a.com/padded");
   check_resolve("http://h:8080/a", "/b", "http://h:8080/b");
   check_resolve(b, "ftp://x/", NULL);
   check_resolve(b, "ws://x/", NULL); // not an http URL
   check_resolve(b, "/a b", NULL);
   check_resolve(b, "http://", NULL);

   net_url x, y;
   parse_kept("http://A.com/x", &x);
   parse_kept("http://a.COM:80/y", &y);
   CHECK(net_url_same_origin(&x, &y));
   parse_kept("https://a.com/x", &y);
   CHECK(!net_url_same_origin(&x, &y));
   parse_kept("http://a.com:81/x", &y);
   CHECK(!net_url_same_origin(&x, &y));
}

static void test_url(void) {
   net_url u;
   CHECK(parse_kept("wss://example.com/socket?vsn=2.0.0", &u) == 0);
   CHECK(u.secure && u.port == 443);
   CHECK(strcmp(u.host, "example.com") == 0);
   CHECK(strcmp(u.path, "/socket?vsn=2.0.0") == 0);

   CHECK(parse_kept("WS://localhost:4000", &u) == 0);
   CHECK(!u.secure && u.port == 4000 && strcmp(u.path, "/") == 0);

   CHECK(parse_kept("ws://host?x=1#frag", &u) == 0);
   CHECK(strcmp(u.path, "/?x=1") == 0);

   CHECK(parse_kept("ws://[::1]:8080/a", &u) == 0);
   CHECK(u.ipv6 && strcmp(u.host, "::1") == 0 && u.port == 8080);

   char host[300];
   CHECK(net_url_host_header(&u, host, sizeof(host)) > 0);
   CHECK(strcmp(host, "[::1]:8080") == 0);
   CHECK(parse_kept("wss://example.com:443/", &u) == 0);
   CHECK(net_url_host_header(&u, host, sizeof(host)) > 0);
   CHECK(strcmp(host, "example.com") == 0);

   CHECK(parse_kept("https://api.openai.com/v1/chat/completions", &u) == 0);
   CHECK(u.scheme == NET_HTTP && u.secure && u.port == 443);
   CHECK(strcmp(u.path, "/v1/chat/completions") == 0);
   CHECK(parse_kept("http://localhost:11434", &u) == 0);
   CHECK(u.scheme == NET_HTTP && !u.secure && u.port == 11434);
   CHECK(parse_kept("HTTP://h/", &u) == 0 && u.port == 80);
   CHECK(parse_kept("wss://h/", &u) == 0 && u.scheme == NET_WS);

   CHECK(parse_kept("ftp://example.com", &u) == -1);
   CHECK(parse_kept("https:/example.com", &u) == -1);
   CHECK(parse_kept("ws://", &u) == -1);
   CHECK(parse_kept("ws://host:0", &u) == -1);
   CHECK(parse_kept("ws://host:65536", &u) == -1);
   CHECK(parse_kept("ws://host:", &u) == -1);
   CHECK(parse_kept("ws://user@host", &u) == -1);
   CHECK(parse_kept("ws://[::1", &u) == -1);
   CHECK(parse_kept("ws://host/a b", &u) == -1);
}

static void test_sha1_base64(void) {
   uint8_t d[20];
   char h[41], b[64];

   websocket_sha1("abc", 3, d);
   hex(d, 20, h);
   CHECK(strcmp(h, "a9993e364706816aba3e25717850c26c9cd0d89d") == 0);

   websocket_sha1("", 0, d);
   hex(d, 20, h);
   CHECK(strcmp(h, "da39a3ee5e6b4b0d3255bfef95601890afd80709") == 0);

   // 56 bytes: the padding needs a second block.
   const char *s = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
   websocket_sha1(s, strlen(s), d);
   hex(d, 20, h);
   CHECK(strcmp(h, "84983e441c3bd26ebaae4aa1f95129e5e54670f1") == 0);

   static uint8_t million[1000000];
   memset(million, 'a', sizeof(million));
   websocket_sha1(million, sizeof(million), d);
   hex(d, 20, h);
   CHECK(strcmp(h, "34aa973cd4c4daa4f61eeb2bdbad27316534016f") == 0);

   CHECK(websocket_base64_encode((const uint8_t *)"", 0, b) == 0 && !b[0]);
   websocket_base64_encode((const uint8_t *)"f", 1, b);
   CHECK(strcmp(b, "Zg==") == 0);
   websocket_base64_encode((const uint8_t *)"fo", 2, b);
   CHECK(strcmp(b, "Zm8=") == 0);
   websocket_base64_encode((const uint8_t *)"foobar", 6, b);
   CHECK(strcmp(b, "Zm9vYmFy") == 0);
}

static void test_handshake(void) {
   // RFC 6455, section 1.3.
   char accept[29];
   websocket_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept);
   CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

   uint8_t random[16];
   memcpy(random, "the sample nonce", 16);
   char key[25];
   websocket_make_key(random, key);
   CHECK(strcmp(key, "dGhlIHNhbXBsZSBub25jZQ==") == 0);

   net_url u;
   parse_kept("ws://example.com:8080/chat", &u);
   const char *headers[] = {"Authorization: Bearer x", NULL};
   const char *protocols[] = {"chat", "superchat", NULL};
   char req[1024];
   int n =
       websocket_build_request(req, sizeof(req), &u, key, headers, protocols);
   CHECK(n > 0);
   CHECK(strstr(req, "GET /chat HTTP/1.1\r\n") == req);
   CHECK(strstr(req, "Host: example.com:8080\r\n") != NULL);
   CHECK(strstr(req, "Sec-WebSocket-Protocol: chat, superchat\r\n") != NULL);
   CHECK(strstr(req, "Authorization: Bearer x\r\n\r\n") != NULL);
   CHECK(websocket_build_request(req, 20, &u, key, NULL, NULL) == -1);
   const char *own[] = {"Host: proxy.example", "Connection: keep-alive",
                        "Sec-WebSocket-Key: x", "Origin: https://app", NULL};
   n = websocket_build_request(req, sizeof(req), &u, key, own, NULL);
   CHECK(n > 0 && strstr(req, "example.com:8080") == NULL);
   CHECK(strstr(req, "\r\nHost: proxy.example\r\n") != NULL);
   CHECK(strstr(req, "keep-alive") == NULL && strstr(req, "Key: x") == NULL);
   CHECK(strstr(req, "\r\nConnection: Upgrade\r\n") != NULL);
   CHECK(strstr(req, "\r\nOrigin: https://app\r\n") != NULL);
   const char *evil[] = {"X: a\r\nY: b", NULL};
   CHECK(websocket_build_request(req, sizeof(req), &u, key, evil, NULL) == -1);

   const char *ok = "HTTP/1.1 101 Switching Protocols\r\n"
                    "upgrade: WebSocket\r\n"
                    "Connection: keep-alive, Upgrade\r\n"
                    "Sec-WebSocket-Accept:  s3pPLMBiTxaQ9kYGzzhZRbK+xOo= \r\n"
                    "\r\n\x81\x00";
   websocket_answer an;
   char err[128];
   CHECK(websocket_parse_response(ok, strlen(ok) + 2, key, NULL, &an, err,
                                  sizeof(err)) == 1);
   CHECK(an.consumed == strlen(ok) - 1); // the frame byte after the headers
   CHECK(an.status == 101 && an.reason_len == 19 && !an.protocol);
   CHECK(an.headers_len == strlen(ok) - 1 - 34 - 2);
   CHECK(memcmp(an.headers, "upgrade:", 8) == 0);
   CHECK(websocket_parse_response(ok, 40, key, NULL, &an, err, sizeof(err)) ==
         0);

   const char *refused = "HTTP/1.1 403 Forbidden\r\n\r\n";
   CHECK(websocket_parse_response(refused, strlen(refused), key, NULL, &an,
                                  err, sizeof(err)) == -1);
   CHECK(strstr(err, "403") != NULL && an.status == 403);
   CHECK(an.reason_len == 9 && memcmp(an.reason, "Forbidden", 9) == 0);

   const char *bad_accept =
       "HTTP/1.1 101 OK\r\nUpgrade: websocket\r\n"
       "Connection: Upgrade\r\n"
       "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n"
       "\r\n";
   CHECK(websocket_parse_response(bad_accept, strlen(bad_accept), key, NULL,
                                  &an, err, sizeof(err)) == -1);

   const char *proto = "HTTP/1.1 101 OK\r\nUpgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"
                       "Sec-WebSocket-Protocol: chat\r\n"
                       "\r\n";
   const char *offered[] = {"superchat", "chat", NULL};
   CHECK(websocket_parse_response(proto, strlen(proto), key, offered, &an, err,
                                  sizeof(err)) == 1);
   CHECK(an.protocol_len == 4 && memcmp(an.protocol, "chat", 4) == 0);
   const char *other[] = {"v2", NULL};
   CHECK(websocket_parse_response(proto, strlen(proto), key, other, &an, err,
                                  sizeof(err)) == -1);
   CHECK(websocket_parse_response(proto, strlen(proto), key, NULL, &an, err,
                                  sizeof(err)) == -1);
}

static void test_utf8(void) {
   CHECK(websocket_utf8_valid((const uint8_t *)"hello", 5));
   CHECK(websocket_utf8_valid((const uint8_t *)"\xc3\xa9t\xc3\xa9", 6));
   CHECK(websocket_utf8_valid((const uint8_t *)"\xf0\x9f\x98\x80", 4));
   CHECK(!websocket_utf8_valid((const uint8_t *)"\xc3", 1));     // truncated
   CHECK(!websocket_utf8_valid((const uint8_t *)"\xc0\xaf", 2)); // overlong
   CHECK(
       !websocket_utf8_valid((const uint8_t *)"\xed\xa0\x80", 3)); // surrogate
   CHECK(!websocket_utf8_valid((const uint8_t *)"\xf4\x90\x80\x80", 4));
   CHECK(!websocket_utf8_valid((const uint8_t *)"\xff", 1));
}

// Frames a server would send (unmasked) and a client would send (masked)
// round-trip through the reader, a byte at a time.
static void test_frames(void) {
   static const uint8_t mask[4] = {1, 2, 3, 4};
   size_t sizes[] = {0, 5, 125, 126, 65535, 65536, 200000};
   for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
      for (int server = 0; server < 2; server++) {
         size_t len = sizes[s];
         uint8_t *payload = malloc(len + 1);
         uint8_t *frame = malloc(len + WEBSOCKET_FRAME_HEADER_MAX);
         for (size_t i = 0; i < len; i++)
            payload[i] = (uint8_t)('a' + i % 26);
         size_t n = websocket_frame_encode(frame, WEBSOCKET_OP_TEXT, payload,
                                           len, server ? mask : NULL);
         size_t expect_hdr = len < 126 ? 2 : len <= 65535 ? 4 : 10;
         CHECK(n == len + expect_hdr + (server ? 4 : 0));

         websocket_reader r;
         websocket_reader_init(&r, server, 1 << 20);
         websocket_event ev = {0};
         size_t step = len > 1000 ? 4093 : 1;
         for (size_t i = 0; i < n; i += step) {
            size_t chunk = n - i < step ? n - i : step;
            websocket_reader_feed(&r, frame + i, chunk);
            ev = websocket_reader_next(&r);
            if (i + chunk < n)
               CHECK(ev.type == WEBSOCKET_EV_NONE);
         }
         CHECK(ev.type == WEBSOCKET_EV_TEXT);
         CHECK(ev.len == len && memcmp(ev.data, payload, len) == 0);
         CHECK(websocket_reader_next(&r).type == WEBSOCKET_EV_NONE);
         websocket_reader_free(&r);
         free(payload);
         free(frame);
      }
   }
}

static void test_fragments_and_control(void) {
   // "Hel" + ping + "lo", then a close, all in one read.
   uint8_t in[] = {0x01, 3,   'H', 'e',  'l', 0x89, 2,    'h', 'i', 0x80,
                   2,    'l', 'o', 0x88, 5,   0x03, 0xE8, 'b', 'y', 'e'};
   websocket_reader r;
   websocket_reader_init(&r, false, 1024);
   // Nothing yet: the buffer isn't allocated (UBSan checks the memcpy).
   CHECK(websocket_reader_feed(&r, NULL, 0));
   CHECK(websocket_reader_next(&r).type == WEBSOCKET_EV_NONE);
   websocket_reader_feed(&r, in, sizeof(in));
   websocket_event ev = websocket_reader_next(&r);
   CHECK(ev.type == WEBSOCKET_EV_PING && ev.len == 2 &&
         memcmp(ev.data, "hi", 2) == 0);
   ev = websocket_reader_next(&r);
   CHECK(ev.type == WEBSOCKET_EV_TEXT && ev.len == 5 &&
         memcmp(ev.data, "Hello", 5) == 0);
   ev = websocket_reader_next(&r);
   CHECK(ev.type == WEBSOCKET_EV_CLOSE && ev.code == 1000 &&
         strcmp(ev.reason, "bye") == 0);
   websocket_reader_free(&r);

   struct {
      uint8_t bytes[8];
      size_t len;
      int code;
   } bad[] = {
       {{0xC1, 0}, 2, 1002},                // reserved bit
       {{0x83, 0}, 2, 1002},                // unknown opcode
       {{0x80, 0}, 2, 1002},                // continuation with no message
       {{0x09, 0}, 2, 1002},                // fragmented ping
       {{0x89, 126, 0, 126}, 4, 1002},      // ping over 125 bytes
       {{0x81, 0x80, 0, 0, 0, 0}, 6, 1002}, // masked from server
       {{0x81, 2, 0xc3, 0x28}, 4, 1007},    // bad UTF-8
       {{0x88, 1, 3}, 3, 1002},             // one-byte close
       {{0x88, 2, 0x03, 0xED}, 4, 1002},    // close code 1005 on the wire
       {{0x82, 126, 0x10, 0x00}, 4, 1009},  // 4096 > limit
   };
   for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
      websocket_reader_init(&r, false, 1024);
      websocket_reader_feed(&r, bad[i].bytes, bad[i].len);
      ev = websocket_reader_next(&r);
      if (ev.type != WEBSOCKET_EV_ERROR || ev.code != bad[i].code) {
         fprintf(stderr, "bad frame %zu: type %d code %d\n", i, ev.type,
                 ev.code);
         failures++;
      }
      websocket_reader_free(&r);
   }

   uint8_t close[125];
   char long_reason[200];
   memset(long_reason, 'x', sizeof(long_reason));
   long_reason[121] = (char)0xc3; // é straddling the 123-byte limit
   long_reason[122] = (char)0xa9;
   long_reason[123] = (char)0xc3;
   long_reason[124] = (char)0xa9;
   long_reason[199] = '\0';
   size_t n = websocket_close_payload(close, 1001, long_reason);
   CHECK(n <= 125 && close[0] == 0x03 && close[1] == 0xE9);
   CHECK(websocket_utf8_valid(close + 2, n - 2));
}

/* HTTP */

static void test_http_request(void) {
   net_url u;
   parse_kept("https://api.example.com/v1/chat?x=1", &u);
   const char *headers[] = {"Authorization: Bearer k",
                            "Content-Type: application/json", NULL};
   char req[1024];
   int n = http_build_request(req, sizeof(req), "POST", &u, headers, true, 42);
   CHECK(n > 0);
   CHECK(strstr(req, "POST /v1/chat?x=1 HTTP/1.1\r\n") == req);
   CHECK(strstr(req, "\r\nHost: api.example.com\r\n") != NULL);
   CHECK(strstr(req, "\r\nAuthorization: Bearer k\r\n") != NULL);
   CHECK(strstr(req, "\r\nUser-Agent: webc/" WEBC_VERSION "\r\n") != NULL);
   CHECK(strstr(req, "\r\nContent-Length: 42\r\n") != NULL);
   CHECK(n > 4 && strcmp(req + n - 4, "\r\n\r\n") == 0);

   const char *ua[] = {"user-agent: mine", NULL};
   n = http_build_request(req, sizeof(req), "GET", &u, ua, false, 0);
   CHECK(n > 0 && strstr(req, "webc/") == NULL);
   CHECK(strstr(req, "Content-Length") == NULL);

   // The caller's Host replaces ours; its framing headers are dropped.
   const char *own[] = {"Host: other.example", "Content-Length: 999",
                        "connection: keep-alive", "Transfer-Encoding: chunked",
                        "X-Keep: 1", NULL};
   n = http_build_request(req, sizeof(req), "POST", &u, own, true, 3);
   CHECK(n > 0 && strstr(req, "api.example.com") == NULL);
   CHECK(strstr(req, "\r\nHost: other.example\r\n") != NULL);
   CHECK(strstr(req, "999") == NULL && strstr(req, "keep-alive") == NULL);
   CHECK(strstr(req, "chunked") == NULL && strstr(req, "X-Keep: 1"));
   CHECK(strstr(req, "\r\nContent-Length: 3\r\n") != NULL);
   CHECK(strstr(req, "Connection") == NULL);
   CHECK(http_header_is("Content-Length : 1", "content-length"));
   CHECK(!http_header_is("Content-Lengthy: 1", "content-length"));
   CHECK(!http_header_is("no colon", "no colon"));

   // A method that expects a body, sent without one, says so.
   n = http_build_request(req, sizeof(req), "POST", &u, NULL, false, 0);
   CHECK(n > 0 && strstr(req, "\r\nContent-Length: 0\r\n") != NULL);
   n = http_build_request(req, sizeof(req), "PATCH", &u, NULL, false, 0);
   CHECK(n > 0 && strstr(req, "\r\nContent-Length: 0\r\n") != NULL);
   n = http_build_request(req, sizeof(req), "DELETE", &u, NULL, false, 0);
   CHECK(n > 0 && strstr(req, "Content-Length") == NULL);

   const char *bad[] = {"X: a\r\nY: b", NULL};
   CHECK(http_build_request(req, sizeof(req), "GET", &u, bad, false, 0) < 0);
   CHECK(http_build_request(req, 20, "GET", &u, NULL, false, 0) < 0);
}

static void test_http_head(void) {
   char err[128];
   http_head h;
   size_t used = 0;
   const char *r = "HTTP/1.1 200 OK\r\n"
                   "Content-Type: text/event-stream\r\n"
                   "Transfer-Encoding: Chunked\r\n"
                   "\r\n"
                   "5\r\nhello";
   size_t len = strlen(r);
   for (size_t i = 0; i < len - 10; i++)
      CHECK(http_parse_head(r, i, false, &h, &used, err, sizeof(err)) == 0);
   CHECK(http_parse_head(r, len, false, &h, &used, err, sizeof(err)) == 1);
   CHECK(h.status == 200 && h.body == HTTP_BODY_CHUNKED);
   CHECK(strcmp(r + used, "5\r\nhello") == 0);
   CHECK(h.version == 11 && h.reason_len == 2 && memcmp(h.reason, "OK", 2) == 0);
   size_t vlen;
   const char *v =
       http_header_find(h.headers, h.headers_len, "content-type", &vlen);
   CHECK(v && vlen == 17 && memcmp(v, "text/event-stream", 17) == 0);
   CHECK(!http_header_find(h.headers, h.headers_len, "content", &vlen));

   r = "HTTP/1.1 404 Not Found\r\nContent-Length:  12 \r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.status == 404 && h.body == HTTP_BODY_LENGTH && h.length == 12);
   CHECK(h.reason_len == 9 && memcmp(h.reason, "Not Found", 9) == 0);
   CHECK(used == strlen(r));
   CHECK(http_parse_head(r, strlen(r), true, &h, &used, err, sizeof(err)) == 1);
   CHECK(h.body == HTTP_BODY_NONE);

   r = "HTTP/1.1 204\r\n\r\n"; // no reason phrase
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.status == 204 && h.reason_len == 0 && h.reason);

   r = "HTTP/1.0 200 OK\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.body == HTTP_BODY_CLOSE && h.headers_len == 0);
   CHECK(h.version == 10);
   r = "HTTP/1.1 204 No Content\r\nContent-Length: 5\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.body == HTTP_BODY_NONE);

   r = "SSH-2.0-OpenSSH\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nContent-Length: 1x\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);

   // Content-Length: repeats must agree, also inside a list.
   r = "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 10\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   CHECK(strstr(err, "conflicting") != NULL);
   r = "HTTP/1.1 200 OK\r\nContent-Length: 5, 6\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 5, 5\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.body == HTTP_BODY_LENGTH && h.length == 5);
   r = "HTTP/1.1 200 OK\r\nContent-Length: 5,\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);

   // Transfer-Encoding: only "chunked" alone, across every line.
   r = "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
       "Transfer-Encoding: gzip\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nTransfer-Encoding: notchunked\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         -1);
   r = "HTTP/1.1 200 OK\r\nTransfer-Encoding:  CHUNKED \r\n"
       "Content-Length: 9\r\n\r\n";
   CHECK(http_parse_head(r, strlen(r), false, &h, &used, err, sizeof(err)) ==
         1);
   CHECK(h.body == HTTP_BODY_CHUNKED);
}

// Decodes body with b, feeding step bytes at a time; returns the body.
static size_t decode_all(http_body *b, const char *body, size_t len,
                         size_t step, char *out, bool *bad) {
   size_t n = 0;
   *bad = false;
   for (size_t i = 0; i < len && !b->done;) {
      size_t k = len - i < step ? len - i : step;
      const char *in = body + i;
      size_t left = k;
      while (left && !b->done) {
         const char *data;
         size_t data_len;
         long used = http_body_decode(b, in, left, &data, &data_len);
         if (used < 0) {
            *bad = true;
            return n;
         }
         memcpy(out + n, data, data_len);
         n += data_len;
         in += used;
         left -= (size_t)used;
      }
      i += k;
   }
   return n;
}

static void test_http_body(void) {
   const char *chunked = "5;ext=1\r\nhello\r\n"
                         "1A\r\n abcdefghijklmnopqrstuvwxy\r\n"
                         "0\r\nTrailer: x\r\n\r\n";
   http_head h = {.body = HTTP_BODY_CHUNKED};
   char out[256];
   bool bad;
   for (size_t step = 1; step <= strlen(chunked); step++) {
      http_body b;
      http_body_init(&b, &h);
      size_t n = decode_all(&b, chunked, strlen(chunked), step, out, &bad);
      CHECK(!bad && b.done);
      CHECK(n == 31 && memcmp(out, "hello abcdefghijklmnopqrstuvwxy", 31) == 0);
   }
   http_body b;
   http_body_init(&b, &h);
   decode_all(&b, "zz\r\n", 4, 4, out, &bad);
   CHECK(bad);
   http_body_init(&b, &h);
   decode_all(&b, "2\r\nabX", 6, 6, out, &bad);
   CHECK(bad);

   http_head len_head = {.body = HTTP_BODY_LENGTH, .length = 4};
   http_body_init(&b, &len_head);
   size_t n = decode_all(&b, "abcdEXTRA", 9, 3, out, &bad);
   CHECK(!bad && b.done && n == 4 && memcmp(out, "abcd", 4) == 0);
}

/* SSE */

typedef struct {
   char log[512];
   size_t len;
} event_source_log;

static void on_sse(event_source_parser *p, const event_source_event *ev,
                   void *user) {
   event_source_log *l = user;
   CHECK(ev->data[ev->len] == '\0' && ev->id == p->last_id);
   l->len += (size_t)snprintf(l->log + l->len, sizeof(l->log) - l->len,
                              "[%s|%s|%s]", ev->type, ev->id, ev->data);
}

static void test_sse(void) {
   const char *stream = ": comment\r\n"
                        "data: {\"a\":1}\r\n\r\n"
                        "event: update\n"
                        "data:line1\n"
                        "data: line2\n"
                        "id: 7\n"
                        "\n"
                        "data\r\r"
                        "event: empty\n\n"
                        "data: [DONE]\n\n";
   size_t len = strlen(stream);
   const char *s = stream;
   for (size_t step = 1; step <= len; step++) {
      event_source_parser p;
      event_source_log l = {0};
      event_source_init(
          &p, &(event_source_desc){.on_event = on_sse, .user_data = &l});
      for (size_t i = 0; i < len; i += step) {
         size_t k = len - i < step ? len - i : step;
         CHECK(event_source_feed(&p, s + i, k));
      }
      CHECK(strcmp(l.log, "[message||{\"a\":1}][update|7|line1\nline2]"
                          "[message|7|][message|7|[DONE]]") == 0);
      CHECK(strcmp(p.last_id, "7") == 0 && p.retry_ms == -1);
      event_source_free(&p);
   }

   // id carries over, can be reset with an empty id:, and survives an event
   // that is never dispatched; retry: takes only digits.
   event_source_parser p;
   event_source_log l = {0};
   event_source_init(&p, &(event_source_desc){.on_event = on_sse,
                                              .user_data = &l});
   const char *more = "id: a\nretry: 3000\n\n"   // no data: not sent
                      "data: x\n\n"
                      "retry: 12x\nid\ndata: y\n\n" // id with no value
                      "id: b\0c\ndata: z\n\n";       // NUL: id ignored
   CHECK(event_source_feed(&p, more, 68));
   CHECK(strcmp(l.log, "[message|a|x][message||y][message||z]") == 0);
   CHECK(p.retry_ms == 3000 && strcmp(p.last_id, "") == 0);
   event_source_free(&p);

   l = (event_source_log){0};
   event_source_init(&p, &(event_source_desc){
                             .on_event = on_sse, .user_data = &l, .max = 16});
   CHECK(!event_source_feed(&p, "data: 0123456789abcdef\n", 23));
   event_source_free(&p);

   // A UTF-8 BOM opening the stream is skipped, however it is split; one
   // later on is just text (here it spoils a field name).
   const char *bom = "\xEF\xBB\xBF" "data: a\n\n"
                     "\xEF\xBB\xBF" "data: b\n\n" "data: c\n\n";
   size_t bom_len = strlen(bom);
   for (size_t step = 1; step <= 4; step++) {
      l = (event_source_log){0};
      event_source_init(&p, &(event_source_desc){.on_event = on_sse,
                                                 .user_data = &l});
      for (size_t i = 0; i < bom_len; i += step) {
         size_t k = bom_len - i < step ? bom_len - i : step;
         CHECK(event_source_feed(&p, bom + i, k));
      }
      CHECK(strcmp(l.log, "[message||a][message||c]") == 0);
      event_source_free(&p);
   }
   // Bytes that only start like a BOM are kept.
   l = (event_source_log){0};
   event_source_init(&p, &(event_source_desc){.on_event = on_sse,
                                              .user_data = &l});
   CHECK(event_source_feed(&p, "\xEF\xBB", 2));
   const char *rest = "x: 1\ndata: d\n\n";
   CHECK(event_source_feed(&p, rest, strlen(rest)));
   CHECK(strcmp(l.log, "[message||d]") == 0 && p.line_len == 0);
   event_source_free(&p);

   // Event names are kept whole, however long.
   char long_stream[256], name[101];
   memset(name, 'e', 100);
   name[100] = '\0';
   snprintf(long_stream, sizeof(long_stream), "event: %s\ndata: x\n\n", name);
   l = (event_source_log){0};
   event_source_init(&p, &(event_source_desc){.on_event = on_sse,
                                              .user_data = &l});
   CHECK(event_source_feed(&p, long_stream, strlen(long_stream)));
   char want[256];
   snprintf(want, sizeof(want), "[%s||x]", name);
   CHECK(strcmp(l.log, want) == 0);
   event_source_free(&p);
}

int main(void) {
   test_url();
   test_sha1_base64();
   test_handshake();
   test_utf8();
   test_frames();
   test_fragments_and_control();
   test_http_request();
   test_url_resolve();
   test_url_encode();
   test_long_url();
   test_http_head();
   test_http_body();
   test_sse();
   free_kept();
   if (failures) {
      fprintf(stderr, "%d failure(s)\n", failures);
      return 1;
   }
   printf("net_proto_test: ok\n");
   return 0;
}
