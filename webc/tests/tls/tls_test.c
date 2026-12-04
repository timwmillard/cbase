/* net_tls against a local HTTPS server with a certificate from a throwaway
 * CA (tls/run.sh): the system roots refuse it, insecure_skip_verify and
 * ca_pem with that CA accept it, another CA doesn't. Usage:
 * tls_test <port> <ca.pem> <other-ca.pem> */

#define WEBC_IMPLEMENTATION
#include "webc.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures;

#define CHECK(cond)                                                            \
   do {                                                                        \
      if (!(cond)) {                                                           \
         fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,      \
                 #cond);                                                       \
         failures++;                                                           \
      }                                                                        \
   } while (0)

typedef struct {
   pthread_mutex_t m;
   pthread_cond_t c;
   bool done;
   int status, code;
   char body[64], error[256];
} result;

static void on_done(http *h, const http_response *res, const net_error *err,
                    void *ud) {
   (void)h;
   result *r = ud;
   pthread_mutex_lock(&r->m);
   r->done = true;
   r->status = res ? res->status : -1;
   r->code = err ? err->code : NET_OK;
   snprintf(r->error, sizeof(r->error), "%s", err ? err->message : "");
   if (res && res->body)
      snprintf(r->body, sizeof(r->body), "%s", res->body);
   pthread_cond_broadcast(&r->c);
   pthread_mutex_unlock(&r->m);
}

static char url[64];

static result get_path(net_tls tls, const char *path);

static result get(net_tls tls) {
   return get_path(tls, "/");
}

static result get_path(net_tls tls, const char *path) {
   char full[96];
   snprintf(full, sizeof(full), "%s%s", url, path + 1);
   result r = {.m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER};
   http *h = http_start(&(http_desc){.on_done = on_done, .user_data = &r,
                                     .tls = tls, .timeout_ms = 10000},
                        &(http_request){.url = full});
   CHECK(h != NULL);
   pthread_mutex_lock(&r.m);
   while (!r.done)
      pthread_cond_wait(&r.c, &r.m);
   pthread_mutex_unlock(&r.m);
   http_free(h);
   return r;
}

static char *slurp(const char *path) {
   FILE *f = fopen(path, "rb");
   if (!f)
      return NULL;
   char *s = calloc(1, 1 << 16);
   if (s && fread(s, 1, (1 << 16) - 1, f) == 0) {
      free(s);
      s = NULL;
   }
   fclose(f);
   return s;
}

int main(int argc, char **argv) {
   if (argc < 4) {
      fprintf(stderr, "usage: tls_test <port> <ca.pem> <other-ca.pem>\n");
      return 1;
   }
   snprintf(url, sizeof(url), "https://127.0.0.1:%s/", argv[1]);
   char *ca = slurp(argv[2]), *other = slurp(argv[3]);
   CHECK(ca && other);

   // Skip first: its connection is pooled, and must not serve the requests
   // below, which verify.
   result r = get((net_tls){.insecure_skip_verify = true});
   CHECK(r.code == NET_OK && r.status == 200 && strcmp(r.body, "secure") == 0);

   r = get((net_tls){0});
   CHECK(r.code == NET_ERR_CERT);
   if (r.code != NET_ERR_CERT)
      fprintf(stderr, "  default: %d %s\n", r.code, r.error);

   r = get((net_tls){.ca_pem = ca});
   CHECK(r.code == NET_OK && strcmp(r.body, "secure") == 0);
   if (r.code)
      fprintf(stderr, "  ca_pem: %d %s\n", r.code, r.error);
   r = get((net_tls){.ca_pem = ca}); // again, on the pooled connection
   CHECK(r.code == NET_OK);

   r = get((net_tls){.ca_pem = other});
   CHECK(r.code == NET_ERR_CERT);
   if (r.code != NET_ERR_CERT)
      fprintf(stderr, "  other ca: %d %s\n", r.code, r.error);

   r = get((net_tls){.ca_pem = "not a certificate"});
   CHECK(r.code == NET_ERR_CERT);

   // A body that runs until the connection closes: complete only if the
   // server ended TLS properly (close_notify), else possibly truncated.
   r = get_path((net_tls){.ca_pem = ca}, "/until-close-clean");
   CHECK(r.code == NET_OK && strcmp(r.body, "secure until close") == 0);
   if (r.code)
      fprintf(stderr, "  until-close-clean: %d %s\n", r.code, r.error);
   r = get_path((net_tls){.ca_pem = ca}, "/until-close");
#if defined(__APPLE__) && !defined(NET_BACKEND_UNIX)
   // Network.framework reports both closes the same way (complete, no
   // error), so this backend can't flag the missing close_notify.
   CHECK(r.code == NET_OK && strcmp(r.body, "secure until close") == 0);
#else
   CHECK(r.code == NET_ERR_CLOSED && strstr(r.error, "truncated") != NULL);
#endif
   if (r.code && r.code != NET_ERR_CLOSED)
      fprintf(stderr, "  until-close: %d %s\n", r.code, r.error);

   // Contexts are shared per configuration: the ones that trust ca must not
   // leak into the default one, or the other way round.
   r = get_path((net_tls){0}, "/close");
   CHECK(r.code == NET_ERR_CERT);
   char *ca_copy = strdup(ca); // the same certificates, another string
   r = get_path((net_tls){.ca_pem = ca_copy}, "/close");
   CHECK(r.code == NET_OK);
   r = get_path((net_tls){.ca_pem = other}, "/close");
   CHECK(r.code == NET_ERR_CERT);
   free(ca_copy);

   // A new TLS connection each time (the server closes them). Not checked,
   // since timing varies, but printed: building a context per connection
   // used to cost tens of milliseconds here.
   struct timespec t0, t1;
   clock_gettime(CLOCK_MONOTONIC, &t0);
   enum { N = 20 };
   for (int i = 0; i < N; i++) {
      r = get_path((net_tls){.ca_pem = ca}, "/close");
      CHECK(r.code == NET_OK);
   }
   clock_gettime(CLOCK_MONOTONIC, &t1);
   double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 +
               (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
   printf("tls_test: %d new connections, %.1f ms each\n", N, ms / N);

   free(ca);
   free(other);
   if (failures) {
      fprintf(stderr, "%d failure(s)\n", failures);
      return 1;
   }
   printf("tls_test: ok\n");
   return 0;
}
