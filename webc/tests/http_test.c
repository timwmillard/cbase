/* Drives the HTTP client (and the SSE parser) against an in-process HTTP
 * server. The path picks the answer; see respond(). Ported from
 * ~/dev/x/chat/tests. */

#define WEBC_IMPLEMENTATION
#include "webc.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

#define BIG_SIZE (3u << 20)

static void sleep_ms(int ms) {
   struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000};
   nanosleep(&ts, NULL);
}

/* Server */

static bool send_str(int fd, const char *s, size_t len) {
   while (len) {
      ssize_t n = send(fd, s, len, 0);
      if (n <= 0)
         return false;
      s += n;
      len -= (size_t)n;
   }
   return true;
}

// Case-insensitive strstr; strcasestr isn't POSIX.
static const char *find(const char *s, const char *what) {
   size_t n = strlen(what);
   for (; *s; s++) {
      if (strncasecmp(s, what, n) == 0)
         return s;
   }
   return NULL;
}

#define SEND(fd, s) send_str(fd, s, strlen(s))

static bool send_chunk(int fd, const char *s) {
   char size[32];
   snprintf(size, sizeof(size), "%zx\r\n", strlen(s));
   return SEND(fd, size) && SEND(fd, s) && SEND(fd, "\r\n");
}

static atomic_int conn_seq, in_flight, peak;

// Answers one request. Returns whether the connection can take another
// (keep-alive): only for answers framed by Content-Length.
static bool respond(int fd, int conn_id, const char *path, const char *headers,
                    const char *body, size_t body_len) {
   char buf[512];
   bool keep = true;
   if (strcmp(path, "/conn") == 0) {
      snprintf(buf, sizeof(buf), "%d", conn_id);
      char head[128];
      snprintf(head, sizeof(head),
               "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n",
               strlen(buf));
      SEND(fd, head);
      SEND(fd, buf);
   } else if (strcmp(path, "/conn-extra") == 0) {
      // More bytes than the Content-Length framed: the connection can't
      // be trusted for the next response.
      snprintf(buf, sizeof(buf),
               "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n%02dEXTRA",
               conn_id % 100);
      SEND(fd, buf);
   } else if (strcmp(path, "/switch") == 0) {
      // A final 101: the connection then speaks another protocol.
      SEND(fd, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: other\r\n"
               "Connection: Upgrade\r\n\r\n\x01\x02 not http");
      keep = false;
   } else if (strcmp(path, "/hold") == 0) {
      int now = atomic_fetch_add(&in_flight, 1) + 1;
      int p = atomic_load(&peak);
      while (now > p && !atomic_compare_exchange_weak(&peak, &p, now)) {
      }
      sleep_ms(150);
      atomic_fetch_sub(&in_flight, 1);
      SEND(fd, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
   } else if (strcmp(path, "/peak") == 0) {
      snprintf(buf, sizeof(buf), "%d", atomic_exchange(&peak, 0));
      char head[128];
      snprintf(head, sizeof(head),
               "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n",
               strlen(buf));
      SEND(fd, head);
      SEND(fd, buf);
   } else if (strcmp(path, "/drop-after") == 0) {
      // Looks reusable, but the server closes it.
      SEND(fd, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
      keep = false;
   } else if (strcmp(path, "/length") == 0) {
      SEND(fd, "HTTP/1.1 200 OK\r\nContent-Length: 11\r\nX-Test: yes\r\n\r\n"
               "hello world");
   } else if (strcmp(path, "/chunked") == 0) {
      SEND(fd, "HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
               "Connection: close\r\n\r\n");
      keep = false;
      const char *parts[] = {"one ", "two ", "three", NULL};
      for (int i = 0; parts[i]; i++) {
         send_chunk(fd, parts[i]);
         sleep_ms(20);
      }
      SEND(fd, "0\r\n\r\n");
   } else if (strcmp(path, "/close") == 0) {
      SEND(fd, "HTTP/1.0 200 OK\r\n\r\nuntil the end");
      keep = false;
   } else if (strcmp(path, "/event_source") == 0) {
      SEND(fd, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
               "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n");
      keep = false;
      send_chunk(fd, ": keep-alive\n\n");
      for (int i = 1; i <= 3; i++) {
         snprintf(buf, sizeof(buf), "data: {\"n\":%d}\n\n", i);
         // Split each event across two chunks.
         size_t half = strlen(buf) / 2;
         char first[256];
         snprintf(first, sizeof(first), "%.*s", (int)half, buf);
         send_chunk(fd, first);
         send_chunk(fd, buf + half);
         sleep_ms(10);
      }
      send_chunk(fd, "data: [DONE]\n\n");
      SEND(fd, "0\r\n\r\n");
   } else if (strcmp(path, "/404") == 0) {
      SEND(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\nnope");
   } else if (strcmp(path, "/big") == 0) {
      snprintf(buf, sizeof(buf),
               "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n\r\n", BIG_SIZE);
      SEND(fd, buf);
      char *big = malloc(BIG_SIZE);
      for (size_t i = 0; i < BIG_SIZE; i++)
         big[i] = (char)('a' + i % 26);
      send_str(fd, big, BIG_SIZE);
      free(big);
   } else if (strncmp(path, "/r/", 3) == 0) {
      // Redirects. The port, for absolute Locations, from the Host header.
      const char *host = find(headers, "\r\nHost: ");
      const char *colon = host ? strchr(host + 8, ':') : NULL;
      int p = colon ? atoi(colon + 1) : 0;
      char loc[128];
      int status = 302;
      if (strcmp(path, "/r/301") == 0)
         status = 301, snprintf(loc, sizeof(loc), "/length");
      else if (strcmp(path, "/r/rel") == 0)
         snprintf(loc, sizeof(loc), "../length#frag");
      else if (strcmp(path, "/r/302") == 0)
         snprintf(loc, sizeof(loc), "/echo");
      else if (strcmp(path, "/r/303") == 0)
         status = 303, snprintf(loc, sizeof(loc), "/echo");
      else if (strcmp(path, "/r/307") == 0)
         status = 307, snprintf(loc, sizeof(loc), "/echo");
      else if (strcmp(path, "/r/308") == 0)
         status = 308, snprintf(loc, sizeof(loc), "/echo");
      else if (strcmp(path, "/r/loop") == 0)
         snprintf(loc, sizeof(loc), "/r/loop");
      else if (strcmp(path, "/r/same") == 0)
         snprintf(loc, sizeof(loc), "http://127.0.0.1:%d/echo", p);
      else if (strcmp(path, "/r/cross") == 0)
         snprintf(loc, sizeof(loc), "http://localhost:%d/echo", p);
      else if (strcmp(path, "/r/two") == 0)
         snprintf(loc, sizeof(loc), "/r/301");
      else
         loc[0] = '\0'; // no Location: not followed
      if (loc[0])
         snprintf(buf, sizeof(buf),
                  "HTTP/1.1 %d Moved\r\nLocation: %s\r\n"
                  "Content-Length: 5\r\n\r\nmoved",
                  status, loc);
      else
         snprintf(buf, sizeof(buf),
                  "HTTP/1.1 302 Found\r\nContent-Length: 2\r\n\r\nhi");
      SEND(fd, buf);
   } else if (strcmp(path, "/echo") == 0) {
      const char *x = find(headers, "\r\nX-Test: ");
      char method[16] = "";
      sscanf(headers, "%15s", method);
      snprintf(buf, sizeof(buf),
               "HTTP/1.1 201 Created\r\nContent-Length: %zu\r\n"
               "X-Seen: %s\r\nX-Method: %s\r\nX-Auth: %s\r\n"
               "X-Type: %s\r\n\r\n",
               body_len, x ? "yes" : "no", method,
               find(headers, "\r\nAuthorization: ") ? "yes" : "no",
               find(headers, "\r\nContent-Type: ") ? "yes" : "no");
      SEND(fd, buf);
      send_str(fd, body, body_len);
   } else if (strcmp(path, "/slow") == 0) {
      SEND(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
               "Connection: close\r\n\r\n");
      keep = false;
      send_chunk(fd, "first");
      sleep_ms(1500);
   } else if (strcmp(path, "/forever") == 0) {
      SEND(fd, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
               "Connection: close\r\n\r\n");
      keep = false;
      for (int i = 0; i < 200 && send_chunk(fd, "tick "); i++)
         sleep_ms(10);
   } else if (strcmp(path, "/truncated") == 0) {
      SEND(fd, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort");
      keep = false;
   } else {
      SEND(fd, "garbage\r\n\r\n");
      keep = false;
   }
   return keep;
}

static void *serve(void *arg) {
   int fd = (int)(intptr_t)arg;
   int conn_id = atomic_fetch_add(&conn_seq, 1) + 1;
   enum { REQ_MAX = 1 << 16 };
   char *buf = malloc(REQ_MAX);
next_request:;
   size_t len = 0;
   char *end = NULL;
   while (!end && len < REQ_MAX - 1) {
      ssize_t n = recv(fd, buf + len, REQ_MAX - 1 - len, 0);
      if (n <= 0)
         goto out;
      len += (size_t)n;
      buf[len] = '\0';
      end = strstr(buf, "\r\n\r\n");
   }
   if (!end)
      goto out;
   size_t head_len = (size_t)(end + 4 - buf);
   size_t body_len = 0;
   const char *cl = find(buf, "\r\nContent-Length: ");
   if (cl && cl < end)
      body_len = (size_t)strtoul(cl + 18, NULL, 10);
   while (len < head_len + body_len && len < REQ_MAX - 1) {
      ssize_t n = recv(fd, buf + len, REQ_MAX - 1 - len, 0);
      if (n <= 0)
         goto out;
      len += (size_t)n;
   }
   char path[256] = "";
   sscanf(buf, "%*s %255s", path);
   *end = '\0';
   if (respond(fd, conn_id, path, buf, buf + head_len, body_len))
      goto next_request; // keep-alive: the client may send another
out:
   free(buf);
   close(fd);
   return NULL;
}

static void *accept_loop(void *arg) {
   int listener = (int)(intptr_t)arg;
   for (;;) {
      int fd = accept(listener, NULL, NULL);
      if (fd < 0)
         return NULL;
      pthread_t t;
      pthread_create(&t, NULL, serve, (void *)(intptr_t)fd);
      pthread_detach(t);
   }
}

static int start_server(void) {
   int fd = socket(AF_INET, SOCK_STREAM, 0);
   int one = 1;
   setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
   struct sockaddr_in a = {0};
   a.sin_family = AF_INET;
   inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
   bind(fd, (struct sockaddr *)&a, sizeof(a));
   listen(fd, 16);
   socklen_t alen = sizeof(a);
   getsockname(fd, (struct sockaddr *)&a, &alen);
   pthread_t t;
   pthread_create(&t, NULL, accept_loop, (void *)(intptr_t)fd);
   pthread_detach(t);
   return ntohs(a.sin_port);
}

/* Client */

typedef struct {
   pthread_mutex_t lock;
   pthread_cond_t cond;
   int status, responses, dones;
   char x_test[16];
   char *body;
   size_t body_len;
   char error[512];
   int error_code;
   int done_status; // from on_done's res, -1 when it was NULL
   char reason[32], done_x_test[16], url[160], method[8], auth[4], type[4];
   bool done_body_null;
   bool buffered; // no on_data
   bool free_on_data;
   int data_delay_ms;
   event_source_parser event_source;
   bool use_sse;
   char events[256];
} result;

static void on_event(event_source_parser *p, const event_source_event *ev,
                     void *user);

static void result_init(result *r) {
   memset(r, 0, sizeof(*r));
   pthread_mutex_init(&r->lock, NULL);
   pthread_cond_init(&r->cond, NULL);
   event_source_init(
       &r->event_source,
       &(event_source_desc){.on_event = on_event, .user_data = r});
}

static void result_free(result *r) {
   free(r->body);
   event_source_free(&r->event_source);
   pthread_mutex_destroy(&r->lock);
   pthread_cond_destroy(&r->cond);
}

static void on_event(event_source_parser *p, const event_source_event *ev,
                     void *user) {
   (void)p;
   result *r = user;
   size_t n = strlen(r->events);
   snprintf(r->events + n, sizeof(r->events) - n, "%s:%s;", ev->type, ev->data);
}

static void on_response(http *h, const http_response *res, void *user) {
   (void)h;
   result *r = user;
   pthread_mutex_lock(&r->lock);
   r->status = res->status;
   r->responses++;
   size_t len;
   const char *v = http_header(res, "x-test", &len);
   if (!v)
      v = http_header(res, "X-SEEN", &len);
   if (v)
      snprintf(r->x_test, sizeof(r->x_test), "%.*s", (int)len, v);
   pthread_mutex_unlock(&r->lock);
}

static void on_data(http *h, const char *data, size_t len, void *user) {
   result *r = user;
   pthread_mutex_lock(&r->lock);
   r->body = realloc(r->body, r->body_len + len + 1);
   memcpy(r->body + r->body_len, data, len);
   r->body_len += len;
   r->body[r->body_len] = '\0';
   if (r->use_sse)
      CHECK(event_source_feed(&r->event_source, data, len));
   bool free_now = r->free_on_data;
   pthread_cond_broadcast(&r->cond);
   pthread_mutex_unlock(&r->lock);
   if (free_now)
      http_free(h); // from inside a callback
   if (r->data_delay_ms)
      sleep_ms(r->data_delay_ms);
}

static void on_done(http *h, const http_response *res, const net_error *err,
                    void *user) {
   (void)h;
   result *r = user;
   pthread_mutex_lock(&r->lock);
   r->dones++;
   r->done_status = res ? res->status : -1;
   r->done_body_null = !res || !res->body;
   if (res) {
      snprintf(r->reason, sizeof(r->reason), "%s", res->reason);
      size_t len;
      const char *v = http_header(res, "x-test", &len); // still valid here
      if (v)
         snprintf(r->done_x_test, sizeof(r->done_x_test), "%.*s", (int)len, v);
      snprintf(r->url, sizeof(r->url), "%s", res->url);
      if ((v = http_header(res, "x-method", &len)))
         snprintf(r->method, sizeof(r->method), "%.*s", (int)len, v);
      if ((v = http_header(res, "x-auth", &len)))
         snprintf(r->auth, sizeof(r->auth), "%.*s", (int)len, v);
      if ((v = http_header(res, "x-type", &len)))
         snprintf(r->type, sizeof(r->type), "%.*s", (int)len, v);
   }
   if (res && res->body) {
      CHECK(!err && res->body[res->body_len] == '\0');
      free(r->body);
      r->body = malloc(res->body_len + 1);
      memcpy(r->body, res->body, res->body_len + 1);
      r->body_len = res->body_len;
   }
   CHECK(!err || (err->code != NET_OK && err->message[0]));
   r->error_code = err ? err->code : NET_OK;
   snprintf(r->error, sizeof(r->error), "%s", err ? err->message : "");
   pthread_cond_broadcast(&r->cond);
   pthread_mutex_unlock(&r->lock);
}

// The callbacks every test uses, with o's options (may be NULL).
static http_desc desc_for(result *r, const http_desc *o) {
   http_desc d = o ? *o : (http_desc){0};
   d.on_response = on_response;
   d.on_data = r->buffered ? NULL : on_data;
   d.on_done = on_done;
   d.user_data = r;
   return d;
}

// Buffered mode: no on_data.

// Waits until done (or some body arrived, with want_data) or 10 s pass.
static bool wait_result(result *r, bool want_data) {
   struct timespec until;
   clock_gettime(CLOCK_REALTIME, &until);
   until.tv_sec += 10;
   pthread_mutex_lock(&r->lock);
   while (!r->dones && !(want_data && r->body_len) &&
          pthread_cond_timedwait(&r->cond, &r->lock, &until) == 0) {
   }
   bool ok = r->dones || (want_data && r->body_len);
   pthread_mutex_unlock(&r->lock);
   return ok;
}

static int port;

// o and req (both may be NULL) add options and the request's headers/body.
static http *send_req(const char *path, result *r, const http_desc *o,
                      const http_request *req) {
   char url[128];
   snprintf(url, sizeof(url), "http://127.0.0.1:%d%s", port, path);
   http_desc d = desc_for(r, o);
   http_request q = req ? *req : (http_request){0};
   q.url = url;
   http *h = http_start(&d, &q);
   CHECK(h != NULL);
   return h;
}

#ifdef NET_TEST_HOOKS
static http *get_url(const char *url, result *r, const http_desc *o) {
   http_desc d = desc_for(r, o);
   http *h = http_start(&d, &(http_request){.url = url});
   CHECK(h != NULL);
   return h;
}
#endif

static http *get(const char *path, result *r, const http_desc *o) {
   return send_req(path, r, o, NULL);
}

static http *get_buffered(const char *path, result *r, size_t max) {
   r->buffered = true;
   return get(path, r, &(http_desc){.max_body_size = max});
}

static void test_simple(void) {
   result r;
   result_init(&r);
   http *h = get("/length", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && r.responses == 1 && r.dones == 1);
   CHECK(r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "hello world") == 0);
   CHECK(strcmp(r.x_test, "yes") == 0);
   CHECK(r.done_status == 200 && strcmp(r.reason, "OK") == 0);
   CHECK(strcmp(r.done_x_test, "yes") == 0);
   CHECK(r.done_body_null); // streamed: no body in on_done
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/chunked", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && r.responses == 1 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "one two three") == 0);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/close", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "until the end") == 0);
   http_free(h);
   result_free(&r);

   // 101 is the final answer, not an interim one to skip.
   result_init(&r);
   h = get("/switch", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 101 && r.done_status == 101 && r.error[0] == '\0');
   if (r.error[0])
      fprintf(stderr, "  101: %s\n", r.error);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/404", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 404 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "nope") == 0);
   http_free(h);
   result_free(&r);
}

static void test_post_and_big(void) {
   result r;
   result_init(&r);
   const char *headers[] = {"X-Test: 1", "Content-Type: application/json",
                            NULL};
   const char *json = "{\"model\":\"m\",\"stream\":true}";
   http *h = send_req("/echo", &r, NULL,
                      &(http_request){
                          .headers = headers,
                          .body = json,
                          .body_len = strlen(json),
                      });
   CHECK(wait_result(&r, false));
   CHECK(r.status == 201 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, json) == 0);
   CHECK(strcmp(r.x_test, "yes") == 0);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/big", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && r.error[0] == '\0');
   CHECK(r.body_len == BIG_SIZE);
   bool same = r.body_len == BIG_SIZE;
   for (size_t i = 0; same && i < BIG_SIZE; i++)
      same = r.body[i] == (char)('a' + i % 26);
   CHECK(same);
   http_free(h);
   result_free(&r);
}

static void test_buffered(void) {
   // Content-Length, chunked and until-close bodies.
   const char *paths[] = {"/length", "/chunked", "/close", "/404"};
   const char *bodies[] = {"hello world", "one two three", "until the end",
                           "nope"};
   for (int i = 0; i < 4; i++) {
      result r;
      result_init(&r);
      http *h = get_buffered(paths[i], &r, 0);
      CHECK(wait_result(&r, false));
      CHECK(r.dones == 1 && r.error[0] == '\0' && !r.done_body_null);
      CHECK(r.body && strcmp(r.body, bodies[i]) == 0);
      http_free(h);
      result_free(&r);
   }

   result r;
   result_init(&r);
   http *h = get_buffered("/404", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.done_status == 404 && strcmp(r.reason, "Not Found") == 0);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get_buffered("/big", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.error[0] == '\0' && r.body_len == BIG_SIZE);
   http_free(h);
   result_free(&r);

   // Over the limit: refused from Content-Length, or as a chunked body grows.
   result_init(&r);
   h = get_buffered("/big", &r, 1000);
   CHECK(wait_result(&r, false));
   CHECK(r.error_code == NET_ERR_TOO_LARGE && r.done_body_null);
   CHECK(r.done_status == 200);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get_buffered("/chunked", &r, 8);
   CHECK(wait_result(&r, false));
   CHECK(r.error_code == NET_ERR_TOO_LARGE && r.done_body_null);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get_buffered("/chunked", &r, 13); // exactly fits
   CHECK(wait_result(&r, false));
   CHECK(r.error[0] == '\0' && r.body && strcmp(r.body, "one two three") == 0);
   http_free(h);
   result_free(&r);

   // A failure before any head: res is NULL.
   result_init(&r);
   h = get_buffered("/garbage", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.done_status == -1 && r.error_code == NET_ERR_PROTOCOL);
   http_free(h);
   result_free(&r);
}

// path, with a POST body and auth headers when post is set.
static void redirect(const char *path, bool post, const http_desc *o,
                     result *r) {
   result_init(r);
   const char *headers[] = {"Authorization: Bearer x",
                            "Content-Type: text/plain", NULL};
   http *h = send_req(path, r, o,
                      &(http_request){
                          .headers = headers,
                          .body = post ? "data" : NULL,
                          .body_len = post ? 4 : 0,
                      });
   CHECK(wait_result(r, false));
   http_free(h);
}

static void test_redirects(void) {
   char want[160];
   result r;
   redirect("/r/301", false, NULL, &r);
   CHECK(r.status == 200 && r.responses == 1 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "hello world") == 0); // not "moved"
   snprintf(want, sizeof(want), "http://127.0.0.1:%d/length", port);
   CHECK(strcmp(r.url, want) == 0);
   result_free(&r);

   redirect("/r/rel", false, NULL, &r);
   CHECK(r.status == 200 && r.body && strcmp(r.body, "hello world") == 0);
   result_free(&r);

   redirect("/r/two", false, NULL, &r);
   CHECK(r.status == 200 && r.body && strcmp(r.body, "hello world") == 0);
   result_free(&r);

   // 302 and 303 after a POST: GET without the body or its headers.
   const char *to_get[] = {"/r/302", "/r/303"};
   for (int i = 0; i < 2; i++) {
      redirect(to_get[i], true, NULL, &r);
      CHECK(r.status == 201 && strcmp(r.method, "GET") == 0);
      CHECK(r.body_len == 0 && strcmp(r.type, "no") == 0);
      CHECK(strcmp(r.auth, "yes") == 0); // same origin
      result_free(&r);
   }

   // 307 and 308 keep the method and body.
   const char *keep[] = {"/r/307", "/r/308"};
   for (int i = 0; i < 2; i++) {
      redirect(keep[i], true, NULL, &r);
      CHECK(r.status == 201 && strcmp(r.method, "POST") == 0);
      CHECK(r.body && strcmp(r.body, "data") == 0 && strcmp(r.type, "yes") == 0);
      result_free(&r);
   }

   redirect("/r/same", false, NULL, &r);
   CHECK(r.status == 201 && strcmp(r.auth, "yes") == 0);
   result_free(&r);

   // Another origin (localhost, not 127.0.0.1): no credentials.
   redirect("/r/cross", false, NULL, &r);
   CHECK(r.status == 201 && strcmp(r.auth, "no") == 0);
   snprintf(want, sizeof(want), "http://localhost:%d/echo", port);
   CHECK(strcmp(r.url, want) == 0);
   result_free(&r);

   redirect("/r/loop", false, NULL, &r);
   CHECK(r.responses == 0 && r.error_code == NET_ERR_PROTOCOL);
   CHECK(strstr(r.error, "too many redirects") && r.done_status == -1);
   result_free(&r);

   redirect("/r/loop", false, &(http_desc){.max_redirects = 2}, &r);
   CHECK(strstr(r.error, "too many redirects (2)"));
   result_free(&r);

   // Off, or no Location: the 3xx itself is the answer.
   redirect("/r/301", false, &(http_desc){.max_redirects = -1}, &r);
   CHECK(r.status == 301 && r.error[0] == '\0');
   CHECK(r.body && strcmp(r.body, "moved") == 0);
   result_free(&r);

   redirect("/r/none", false, NULL, &r);
   CHECK(r.status == 302 && r.body && strcmp(r.body, "hi") == 0);
   result_free(&r);
}

static void test_keep_alive(void) {
   // Two requests in a row share one connection.
   result r;
   char first[16], second[16];
   result_init(&r);
   http *h = get_buffered("/conn", &r, 0);
   CHECK(wait_result(&r, false));
   snprintf(first, sizeof(first), "%s", r.body ? r.body : "");
   http_free(h);
   result_free(&r);
   result_init(&r);
   h = get_buffered("/conn", &r, 0);
   CHECK(wait_result(&r, false));
   snprintf(second, sizeof(second), "%s", r.body ? r.body : "");
   http_free(h);
   result_free(&r);
   CHECK(first[0] && strcmp(first, second) == 0);

   // A response with bytes after its body: the body is what was framed,
   // and the connection isn't reused.
   result_init(&r);
   h = get_buffered("/conn-extra", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.error[0] == '\0' && r.body && strlen(r.body) == 2);
   int extra_conn = r.body ? atoi(r.body) : -1;
   http_free(h);
   result_free(&r);
   result_init(&r);
   h = get_buffered("/conn", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.body && atoi(r.body) % 100 != extra_conn);
   char third[16];
   snprintf(third, sizeof(third), "%s", r.body ? r.body : "");
   http_free(h);
   result_free(&r);

   // http_close_idle lets the kept connection go: the next request opens
   // a new one.
   http_close_idle();
   result_init(&r);
   h = get_buffered("/conn", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.body && strcmp(r.body, third) != 0);
   http_free(h);
   result_free(&r);

   // The server closes a connection that looked reusable: the next request
   // still works (on a new connection).
   for (int i = 0; i < 3; i++) {
      result_init(&r);
      h = get_buffered(i == 1 ? "/length" : "/drop-after", &r, 0);
      CHECK(wait_result(&r, false));
      CHECK(r.error[0] == '\0' && r.done_status == 200);
      http_free(h);
      result_free(&r);
   }
   // A POST is never sent twice, so it relies on the check before reuse:
   // let the server's close arrive first.
   for (int i = 0; i < 2; i++) {
      sleep_ms(20);
      result_init(&r);
      const char *b = "x";
      http *p = send_req(i ? "/echo" : "/drop-after", &r, NULL,
                         &(http_request){.body = b, .body_len = 1});
      CHECK(wait_result(&r, false));
      CHECK(r.error[0] == '\0');
      http_free(p);
      result_free(&r);
   }
}

static void test_host_limit(void) {
   // Ten at once to one host: at most six run together, all finish.
   enum { N = 10 };
   result rs[N];
   http *hs[N];
   for (int i = 0; i < N; i++) {
      result_init(&rs[i]);
      hs[i] = get_buffered("/hold", &rs[i], 0);
   }
   for (int i = 0; i < N; i++) {
      CHECK(wait_result(&rs[i], false));
      CHECK(rs[i].error[0] == '\0' && rs[i].body &&
            strcmp(rs[i].body, "ok") == 0);
      http_free(hs[i]);
      result_free(&rs[i]);
   }
   result r;
   result_init(&r);
   http *h = get_buffered("/peak", &r, 0);
   CHECK(wait_result(&r, false));
   CHECK(r.body && atoi(r.body) >= 2 && atoi(r.body) <= 6);
   http_free(h);
   result_free(&r);

   // Queued behind six: the total timeout counts the wait, and http_free
   // wakes a waiter without a callback.
   for (int i = 0; i < 6; i++) {
      result_init(&rs[i]);
      hs[i] = get_buffered("/hold", &rs[i], 0);
   }
   sleep_ms(30);
   result_init(&r);
   r.buffered = true;
   h = get("/length", &r, &(http_desc){.timeout_ms = 50});
   CHECK(wait_result(&r, false));
   CHECK(r.error_code == NET_ERR_TIMEOUT && r.done_status == -1);
   http_free(h);
   result_free(&r);
   // Without a total timeout, the connect timeout bounds the wait.
   result_init(&r);
   r.buffered = true;
   h = get("/length", &r, &(http_desc){.connect_timeout_ms = 50});
   CHECK(wait_result(&r, false));
   CHECK(r.error_code == NET_ERR_TIMEOUT && r.done_status == -1);
   CHECK(strstr(r.error, "no free connection") != NULL);
   http_free(h);
   result_free(&r);
   result_init(&r);
   h = get_buffered("/length", &r, 0);
   http_free(h); // while it waits for a slot
   sleep_ms(50);
   CHECK(r.dones == 0);
   result_free(&r);
   for (int i = 0; i < 6; i++) {
      CHECK(wait_result(&rs[i], false) && rs[i].error[0] == '\0');
      http_free(hs[i]);
      result_free(&rs[i]);
   }
}

// A DNS lookup that hangs no longer holds up timeouts or http_free (the
// POSIX backend resolves on a helper thread; NET_TEST_HOOKS makes
// *.hang.test hang for 2 s).
static void test_dns_hang(void) {
#ifdef NET_TEST_HOOKS
   struct timespec t0, t1;
   result r;
   result_init(&r);
   r.buffered = true;
   clock_gettime(CLOCK_MONOTONIC, &t0);
   http *h = get_url("http://x.hang.test/", &r,
                     &(http_desc){.connect_timeout_ms = 200});
   CHECK(wait_result(&r, false));
   clock_gettime(CLOCK_MONOTONIC, &t1);
   long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
   CHECK(r.error_code == NET_ERR_TIMEOUT && ms < 1000);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get_url("http://y.hang.test/", &r, NULL);
   sleep_ms(50);
   clock_gettime(CLOCK_MONOTONIC, &t0);
   http_free(h); // while it resolves
   clock_gettime(CLOCK_MONOTONIC, &t1);
   ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
   CHECK(ms < 100 && r.dones == 0);
   result_free(&r);
#endif
}

// A host whose first address never answers (its SYNs are dropped) is
// still reached through the second within the connect timeout: each
// address gets a share of it. *.blackhole.test (NET_TEST_HOOKS, the POSIX
// backend) resolves to 127.0.0.2, then 127.0.0.1.
static void test_blackhole_first(void) {
#ifdef NET_TEST_HOOKS
   // On 127.0.0.2, a listener that never accepts, with its queue filled:
   // further connection attempts get no answer.
   int silent = socket(AF_INET, SOCK_STREAM, 0);
   struct sockaddr_in a = {0};
   a.sin_family = AF_INET;
   a.sin_port = htons((uint16_t)port);
   inet_pton(AF_INET, "127.0.0.2", &a.sin_addr);
   if (bind(silent, (struct sockaddr *)&a, sizeof(a)) != 0 ||
       listen(silent, 0) != 0) {
      fprintf(stderr, "  blackhole: no 127.0.0.2 here, skipped\n");
      close(silent);
      return;
   }
   int fill[4];
   for (int i = 0; i < 4; i++) {
      fill[i] = socket(AF_INET, SOCK_STREAM, 0);
      fcntl(fill[i], F_SETFL, O_NONBLOCK);
      connect(fill[i], (struct sockaddr *)&a, sizeof(a));
   }
   sleep_ms(200);

   char url[96];
   snprintf(url, sizeof(url), "http://x.blackhole.test:%d/length", port);
   struct timespec t0, t1;
   result r;
   result_init(&r);
   r.buffered = true;
   clock_gettime(CLOCK_MONOTONIC, &t0);
   http *h = get_url(url, &r, &(http_desc){.connect_timeout_ms = 2000});
   CHECK(wait_result(&r, false));
   clock_gettime(CLOCK_MONOTONIC, &t1);
   long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
   CHECK(r.error_code == NET_OK && r.body && strcmp(r.body, "hello world") == 0);
   CHECK(ms >= 900 && ms < 1800); // half the timeout on 127.0.0.2
   if (r.error_code)
      fprintf(stderr, "  blackhole: %s after %ld ms\n", r.error, ms);
   http_free(h);
   result_free(&r);
   for (int i = 0; i < 4; i++)
      close(fill[i]);
   close(silent);
#endif
}

static void test_sse_stream(void) {
   result r;
   result_init(&r);
   r.use_sse = true;
   http *h = get("/event_source", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && r.error[0] == '\0');
   CHECK(strcmp(r.events, "message:{\"n\":1};message:{\"n\":2};"
                          "message:{\"n\":3};message:[DONE];") == 0);
   http_free(h);
   result_free(&r);
}

static void test_errors(void) {
   result r;
   result_init(&r);
   http *h = get("/truncated", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.status == 200 && strstr(r.error, "before the end") != NULL);
   CHECK(r.error_code == NET_ERR_CLOSED);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/garbage", &r, NULL);
   CHECK(wait_result(&r, false));
   CHECK(r.responses == 0 && strstr(r.error, "not an HTTP response"));
   CHECK(r.error_code == NET_ERR_PROTOCOL);
   http_free(h);
   result_free(&r);

   result_init(&r);
   h = get("/slow", &r, &(http_desc){.idle_timeout_ms = 300});
   CHECK(wait_result(&r, false));
   CHECK(r.body && strcmp(r.body, "first") == 0);
   CHECK(strstr(r.error, "no answer") != NULL);
   CHECK(r.error_code == NET_ERR_TIMEOUT);
   http_free(h);
   result_free(&r);

   // The total timeout stops a body that never stalls long enough for the
   // idle timeout.
   result_init(&r);
   struct timespec t0, t1;
   clock_gettime(CLOCK_MONOTONIC, &t0);
   h = get("/forever", &r, &(http_desc){.timeout_ms = 300});
   CHECK(wait_result(&r, false));
   clock_gettime(CLOCK_MONOTONIC, &t1);
   long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
   CHECK(r.error_code == NET_ERR_TIMEOUT && strstr(r.error, "after 300 ms"));
   CHECK(r.body_len > 0 && ms >= 250 && ms < 1500);
   http_free(h);
   result_free(&r);

   // A final body callback can run past the deadline without another read.
   result_init(&r);
   r.data_delay_ms = 400;
   h = get("/length", &r, &(http_desc){.timeout_ms = 300});
   CHECK(wait_result(&r, false));
   CHECK(r.body_len > 0 && r.error_code == NET_ERR_TIMEOUT);
   http_free(h);
   result_free(&r);

   // A port nothing listens on.
   int fd = socket(AF_INET, SOCK_STREAM, 0);
   struct sockaddr_in a = {0};
   a.sin_family = AF_INET;
   inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
   bind(fd, (struct sockaddr *)&a, sizeof(a));
   socklen_t alen = sizeof(a);
   getsockname(fd, (struct sockaddr *)&a, &alen);
   close(fd);
   char url[64];
   snprintf(url, sizeof(url), "http://127.0.0.1:%d/", ntohs(a.sin_port));
   result_init(&r);
   http_desc d = desc_for(&r, NULL);
   h = http_start(&d, &(http_request){.url = url});
   CHECK(wait_result(&r, false));
   CHECK(r.responses == 0 && r.error[0] != '\0');
   CHECK(r.error_code == NET_ERR_CONNECT);
   http_free(h);
   result_free(&r);

   CHECK(http_start(&d, &(http_request){.url = "ws://127.0.0.1/"}) == NULL);
   CHECK(http_start(&d, &(http_request){.url = "http://"}) == NULL);
   CHECK(http_start(&d, &(http_request){0}) == NULL);
   CHECK(http_start(&d, NULL) == NULL);
   CHECK(http_start(NULL, &(http_request){.url = "http://"}) == NULL);
}

static void test_free_mid_stream(void) {
   result r;
   result_init(&r);
   http *h = get("/forever", &r, NULL);
   CHECK(wait_result(&r, true));
   http_free(h);
   pthread_mutex_lock(&r.lock);
   size_t len = r.body_len;
   int dones = r.dones;
   pthread_mutex_unlock(&r.lock);
   sleep_ms(100);
   CHECK(r.body_len == len); // no callback after http_free returned
   CHECK(dones == 0 && r.dones == 0);
   result_free(&r);

   result_init(&r);
   r.free_on_data = true;
   get("/forever", &r, NULL);
   CHECK(wait_result(&r, true));
   sleep_ms(100);
   pthread_mutex_lock(&r.lock);
   CHECK(r.body_len == 5 && r.dones == 0);
   pthread_mutex_unlock(&r.lock);
   result_free(&r);
}

int main(void) {
   signal(SIGPIPE, SIG_IGN); // the server writing to freed requests
   port = start_server();
   test_simple();
   test_post_and_big();
   test_buffered();
   test_redirects();
   test_keep_alive();
   test_host_limit();
   test_dns_hang();
   test_blackhole_first();
   test_sse_stream();
   test_errors();
   test_free_mid_stream();
   sleep_ms(50); // let freed requests' threads finish, for leak checkers
   http_close_idle();
   if (failures) {
      fprintf(stderr, "%d failure(s)\n", failures);
      return 1;
   }
   printf("http_test: ok\n");
   return 0;
}
