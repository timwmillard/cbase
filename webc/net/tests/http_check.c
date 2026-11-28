/* http_check [-X method] [-H "Name: value"]... [-d body] [-k] <url>: a tiny
 * curl for checking by hand against real servers. Prints the status and
 * headers to stderr and streams the body to stdout; exits 0 for a 2xx
 * answer. -k: insecure_skip_verify. Not part of make test (needs the
 * internet): make -C net/tests check-live runs a few. */

#define _POSIX_C_SOURCE 200809L

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "net/net.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int status;
static bool done, failed;

static void on_response(http *h, const http_response *res, void *user) {
   (void)h, (void)user;
   fprintf(stderr, "HTTP/1.%d %d %s (%s)\n%.*s\n", res->version % 10,
           res->status, res->reason, res->url, (int)res->headers_len,
           res->headers);
   status = res->status;
}

static void on_data(http *h, const char *data, size_t len, void *user) {
   (void)h, (void)user;
   fwrite(data, 1, len, stdout);
   fflush(stdout);
}

static void on_done(http *h, const http_response *res, const net_error *err,
                    void *user) {
   (void)h, (void)res, (void)user;
   if (err)
      fprintf(stderr, "\nerror %d: %s\n", err->code, err->message);
   pthread_mutex_lock(&lock);
   done = true;
   failed = err != NULL;
   pthread_cond_signal(&cond);
   pthread_mutex_unlock(&lock);
}

int main(int argc, char **argv) {
   http_request q = {0};
   http_desc d = {.on_response = on_response,
                  .on_data = on_data,
                  .on_done = on_done,
                  .timeout_ms = 60000};
   const char *headers[32];
   int n_headers = 0;
   for (int i = 1; i < argc; i++) {
      if (strcmp(argv[i], "-X") == 0 && i + 1 < argc)
         q.method = argv[++i];
      else if (strcmp(argv[i], "-H") == 0 && i + 1 < argc && n_headers < 31)
         headers[n_headers++] = argv[++i];
      else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
         q.body = argv[++i];
         q.body_len = strlen(argv[i]);
      } else if (strcmp(argv[i], "-k") == 0)
         d.tls.insecure_skip_verify = true;
      else
         q.url = argv[i];
   }
   if (!q.url) {
      fprintf(stderr, "usage: http_check [-X method] [-H header]... "
                      "[-d body] [-k] <url>\n");
      return 2;
   }
   headers[n_headers] = NULL;
   q.headers = headers;
   http *h = http_start(&d, &q);
   if (!h) {
      fprintf(stderr, "bad url\n");
      return 2;
   }
   pthread_mutex_lock(&lock);
   while (!done)
      pthread_cond_wait(&cond, &lock);
   bool ok = !failed && status >= 200 && status < 300;
   pthread_mutex_unlock(&lock);
   http_free(h);
   return ok ? 0 : 1;
}
