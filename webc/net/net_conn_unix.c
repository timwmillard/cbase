/* Unix core: POSIX sockets and poll, and for TLS the system's libssl
 * (OpenSSL 1.1+, OpenSSL 3 or LibreSSL) loaded at runtime, so the build needs
 * no TLS headers or library. A pipe is the wake-up.
 */

#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE // SO_NOSIGPIPE
#endif

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net_conn.h"
#include "net_sys.h"

/* libssl, resolved at runtime */

typedef struct ssl_st SSL;
typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_method_st SSL_METHOD;
typedef struct x509_verify_param_st X509_VERIFY_PARAM;
typedef struct bio_st BIO;
typedef struct x509_st X509;
typedef struct x509_store_st X509_STORE;

enum {
   SSL_ERROR_SSL = 1,
   SSL_ERROR_WANT_READ = 2,
   SSL_ERROR_WANT_WRITE = 3,
   SSL_ERROR_SYSCALL = 5,
   SSL_ERROR_ZERO_RETURN = 6,
   SSL_VERIFY_PEER = 1,
   SSL_CTRL_MODE = 33,
   SSL_CTRL_SET_TLSEXT_HOSTNAME = 55,
   SSL_CTRL_SET_MIN_PROTO_VERSION = 123,
   TLSEXT_NAMETYPE_host_name = 0,
   TLS1_2_VERSION = 0x0303,
   SSL_MODE_ENABLE_PARTIAL_WRITE = 0x1,
   SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER = 0x2,
};

static struct {
   const SSL_METHOD *(*TLS_client_method)(void);
   SSL_CTX *(*SSL_CTX_new)(const SSL_METHOD *);
   void (*SSL_CTX_free)(SSL_CTX *);
   long (*SSL_CTX_ctrl)(SSL_CTX *, int, long, void *);
   int (*SSL_CTX_set_default_verify_paths)(SSL_CTX *);
   int (*SSL_CTX_load_verify_locations)(SSL_CTX *, const char *, const char *);
   void (*SSL_CTX_set_verify)(SSL_CTX *, int, void *);
   SSL *(*SSL_new)(SSL_CTX *);
   void (*SSL_free)(SSL *);
   int (*SSL_set_fd)(SSL *, int);
   long (*SSL_ctrl)(SSL *, int, long, void *);
   int (*SSL_set1_host)(SSL *, const char *);
   int (*SSL_connect)(SSL *);
   int (*SSL_read)(SSL *, void *, int);
   int (*SSL_write)(SSL *, const void *, int);
   int (*SSL_pending)(const SSL *);
   int (*SSL_get_error)(const SSL *, int);
   int (*SSL_shutdown)(SSL *);
   long (*SSL_get_verify_result)(const SSL *);
   // Optional: better errors, TLS 1.2 minimum on LibreSSL, IP literals.
   int (*SSL_CTX_set_min_proto_version)(SSL_CTX *, int);
   X509_VERIFY_PARAM *(*SSL_get0_param)(SSL *);
   int (*X509_VERIFY_PARAM_set1_ip_asc)(X509_VERIFY_PARAM *, const char *);
   const char *(*X509_verify_cert_error_string)(long);
   // For net_tls.ca_pem.
   BIO *(*BIO_new_mem_buf)(const void *, int);
   int (*BIO_free)(BIO *);
   X509 *(*PEM_read_bio_X509)(BIO *, X509 **, void *, void *);
   void (*X509_free)(X509 *);
   X509_STORE *(*SSL_CTX_get_cert_store)(const SSL_CTX *);
   int (*X509_STORE_add_cert)(X509_STORE *, X509 *);
   unsigned long (*ERR_get_error)(void);
   void (*ERR_error_string_n)(unsigned long, char *, size_t);
   void (*ERR_clear_error)(void);
   bool loaded;
   char error[256];
} ssl;

static pthread_once_t ssl_once = PTHREAD_ONCE_INIT;

static void load_libssl(void) {
   static const char *const names[] = {
       "libssl.so.3",   // Linux, OpenSSL 3
       "libssl.so.30",  // FreeBSD 14
       "libssl.so.1.1", // Linux, OpenSSL 1.1
       "libssl.so.111", // FreeBSD 13
       "libssl.so",     // OpenBSD, NetBSD, DragonFly, illumos
       NULL,
   };
   void *lib = NULL;
   const char *env = getenv("NET_LIBSSL");
   if (env && env[0]) {
      lib = dlopen(env, RTLD_NOW | RTLD_LOCAL);
   } else {
      for (int i = 0; !lib && names[i]; i++)
         lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
   }
   if (!lib) {
      snprintf(ssl.error, sizeof(ssl.error),
               "no usable libssl found (set NET_LIBSSL to its path)");
      return;
   }

   // POSIX guarantees dlsym's result converts to a function pointer.
#define REQUIRED(name)                                                         \
   do {                                                                        \
      *(void **)&ssl.name = dlsym(lib, #name);                                 \
      if (!ssl.name) {                                                         \
         snprintf(ssl.error, sizeof(ssl.error),                                \
                  "libssl is too old (no %s); need OpenSSL 1.1 or newer",      \
                  #name);                                                      \
         return;                                                               \
      }                                                                        \
   } while (0)
#define OPTIONAL(name) *(void **)&ssl.name = dlsym(lib, #name)

   REQUIRED(TLS_client_method);
   REQUIRED(SSL_CTX_new);
   REQUIRED(SSL_CTX_free);
   REQUIRED(SSL_CTX_ctrl);
   REQUIRED(SSL_CTX_set_default_verify_paths);
   REQUIRED(SSL_CTX_load_verify_locations);
   REQUIRED(SSL_CTX_set_verify);
   REQUIRED(SSL_new);
   REQUIRED(SSL_free);
   REQUIRED(SSL_set_fd);
   REQUIRED(SSL_ctrl);
   REQUIRED(SSL_set1_host);
   REQUIRED(SSL_connect);
   REQUIRED(SSL_read);
   REQUIRED(SSL_write);
   REQUIRED(SSL_pending);
   REQUIRED(SSL_get_error);
   REQUIRED(SSL_shutdown);
   REQUIRED(SSL_get_verify_result);
   OPTIONAL(SSL_CTX_set_min_proto_version);
   OPTIONAL(SSL_get0_param);
   OPTIONAL(X509_VERIFY_PARAM_set1_ip_asc);
   OPTIONAL(X509_verify_cert_error_string);
   OPTIONAL(BIO_new_mem_buf);
   OPTIONAL(BIO_free);
   OPTIONAL(PEM_read_bio_X509);
   OPTIONAL(X509_free);
   OPTIONAL(SSL_CTX_get_cert_store);
   OPTIONAL(X509_STORE_add_cert);
   OPTIONAL(ERR_get_error);
   OPTIONAL(ERR_error_string_n);
   OPTIONAL(ERR_clear_error);
#undef REQUIRED
#undef OPTIONAL
   ssl.loaded = true;
}

/* Connection */

struct net_conn {
   int fd;
   int wake[2];
   atomic_bool cancelled;
   SSL_CTX *ctx;
   SSL *ssl;
   // What TLS needs before a read or write can go on (POLLIN or POLLOUT).
   short read_wants, write_wants;
   int code;
   char error[256];
};

net_conn *net_conn_new(void) {
   net_conn *c = NET_CALLOC(1, sizeof(*c));
   if (!c)
      return NULL;
   c->fd = -1;
   c->read_wants = POLLIN;
   c->write_wants = POLLOUT;
   if (pipe(c->wake) != 0) {
      NET_FREE(c);
      return NULL;
   }
   for (int i = 0; i < 2; i++) {
      fcntl(c->wake[i], F_SETFD, FD_CLOEXEC);
      fcntl(c->wake[i], F_SETFL, fcntl(c->wake[i], F_GETFL) | O_NONBLOCK);
   }
   return c;
}

void net_conn_free(net_conn *c) {
   if (!c)
      return;
   if (c->ssl) {
      ssl.SSL_shutdown(c->ssl);
      ssl.SSL_free(c->ssl);
   }
   if (c->ctx)
      ssl.SSL_CTX_free(c->ctx);
   if (c->fd >= 0)
      close(c->fd);
   close(c->wake[0]);
   close(c->wake[1]);
   NET_FREE(c);
}

const char *net_conn_error(const net_conn *c) {
   return c->error;
}

int net_conn_code(const net_conn *c) {
   return c->code;
}

void net_conn_wake(net_conn *c) {
   ssize_t r = write(c->wake[1], "x", 1);
   (void)r; // a full pipe already means "wake up"
}

void net_conn_cancel(net_conn *c) {
   atomic_store(&c->cancelled, true);
   net_conn_wake(c);
}

static void drain_wake(net_conn *c) {
   char buf[64];
   while (read(c->wake[0], buf, sizeof(buf)) > 0) {
   }
}

// poll on the socket for events (POLLIN / POLLOUT) and on the wake-up pipe.
static int poll_socket(net_conn *c, short events, int64_t deadline) {
   for (;;) {
      if (atomic_load(&c->cancelled)) {
         NET_CONN_FAIL(c, NET_ERR_CANCELLED, "cancelled");
         return NET_CONN_ERR;
      }
      int timeout = -1;
      if (deadline >= 0) {
         int64_t left = deadline - net_now_ms();
         if (left <= 0)
            return 0;
         timeout = left > INT_MAX ? INT_MAX : (int)left;
      }
      struct pollfd p[2] = {{c->fd, events, 0}, {c->wake[0], POLLIN, 0}};
      int r = poll(p, 2, timeout);
      if (r < 0) {
         if (errno == EINTR)
            continue;
         NET_CONN_FAIL(c, NET_ERR_CLOSED, "poll: %s", strerror(errno));
         return NET_CONN_ERR;
      }
      int ready = 0;
      if (r > 0 && p[1].revents) {
         drain_wake(c);
         if (atomic_load(&c->cancelled))
            continue;
         ready |= NET_WAKE;
      }
      if (r > 0 && p[0].revents)
         ready |= NET_READ | NET_WRITE; // the caller retries what it wanted
      if (ready)
         return ready;
   }
}

int net_conn_wait(net_conn *c, int events, int64_t deadline) {
   // Decrypted bytes waiting in libssl don't show up in poll.
   if ((events & NET_READ) && c->ssl && ssl.SSL_pending(c->ssl) > 0)
      return NET_READ;
   short ev = 0;
   if (events & NET_READ)
      ev |= c->read_wants;
   if (events & NET_WRITE)
      ev |= c->write_wants;
   int r = poll_socket(c, ev, deadline);
   if (r > 0 && (r & (NET_READ | NET_WRITE)))
      r = (r & ~(NET_READ | NET_WRITE)) | (events & (NET_READ | NET_WRITE));
   return r;
}

/* I/O */

static const char *ssl_error_string(char *buf, size_t cap) {
   unsigned long e = ssl.ERR_get_error ? ssl.ERR_get_error() : 0;
   if (e && ssl.ERR_error_string_n) {
      ssl.ERR_error_string_n(e, buf, cap);
      return buf;
   }
   return errno ? strerror(errno) : "TLS error";
}

static long tls_result(net_conn *c, int r, short *want) {
   if (r > 0)
      return r;
   switch (ssl.SSL_get_error(c->ssl, r)) {
   case SSL_ERROR_WANT_READ:
      *want = POLLIN;
      return NET_CONN_AGAIN;
   case SSL_ERROR_WANT_WRITE:
      *want = POLLOUT;
      return NET_CONN_AGAIN;
   case SSL_ERROR_ZERO_RETURN:
      return NET_CONN_EOF;
   case SSL_ERROR_SYSCALL:
      if (r == 0 && errno == 0)
         return NET_CONN_EOF; // closed without close_notify (OpenSSL 1.1)
      // fall through
   default: {
      char buf[200];
      NET_CONN_FAIL(c, NET_ERR_TLS, "TLS: %s",
                    ssl_error_string(buf, sizeof(buf)));
      return NET_CONN_ERR;
   }
   }
}

static void tls_prepare(void) {
   if (ssl.ERR_clear_error)
      ssl.ERR_clear_error();
   errno = 0;
}

// A failed recv or send on the open connection.
static void io_error(net_conn *c) {
   NET_CONN_FAIL(c, errno == ETIMEDOUT ? NET_ERR_TIMEOUT : NET_ERR_CLOSED, "%s",
                 strerror(errno));
}

long net_conn_read(net_conn *c, void *buf, size_t n) {
   if (c->ssl) {
      tls_prepare();
      int r = ssl.SSL_read(c->ssl, buf, n > INT_MAX ? INT_MAX : (int)n);
      c->read_wants = POLLIN;
      return tls_result(c, r, &c->read_wants);
   }
   for (;;) {
      ssize_t r = recv(c->fd, buf, n, 0);
      if (r > 0)
         return (long)r;
      if (r == 0)
         return NET_CONN_EOF;
      if (errno == EINTR)
         continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK)
         return NET_CONN_AGAIN;
      io_error(c);
      return NET_CONN_ERR;
   }
}

long net_conn_write(net_conn *c, const void *buf, size_t n) {
   if (c->ssl) {
      tls_prepare();
      int r = ssl.SSL_write(c->ssl, buf, n > INT_MAX ? INT_MAX : (int)n);
      c->write_wants = POLLOUT;
      long res = tls_result(c, r, &c->write_wants);
      if (res == NET_CONN_EOF) {
         NET_CONN_FAIL(c, NET_ERR_CLOSED, "connection closed by peer");
         return NET_CONN_ERR;
      }
      return res;
   }
   for (;;) {
      ssize_t r = send(c->fd, buf, n, 0);
      if (r >= 0)
         return (long)r;
      if (errno == EINTR)
         continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK)
         return NET_CONN_AGAIN;
      io_error(c);
      return NET_CONN_ERR;
   }
}

/* Resolving: getaddrinfo can't be cancelled and ignores deadlines, so it
 * runs on a helper thread, and the network thread waits for its pipe or
 * the wake-up. If the request gives up, the helper finishes on its own and
 * the last of the two to let go frees the job. */

typedef struct {
   pthread_mutex_t lock;
   int refs;
   int done[2]; // the helper writes a byte when it has an answer
   char host[256], port[8];
   struct addrinfo *list;
   int gai;
} dns_job;

static void dns_release(dns_job *j) {
   pthread_mutex_lock(&j->lock);
   bool last = --j->refs == 0;
   pthread_mutex_unlock(&j->lock);
   if (!last)
      return;
   if (j->list)
      freeaddrinfo(j->list);
   close(j->done[0]);
   close(j->done[1]);
   pthread_mutex_destroy(&j->lock);
   NET_FREE(j);
}

static const struct addrinfo dns_hints = {.ai_family = AF_UNSPEC,
                                          .ai_socktype = SOCK_STREAM};

static void dns_run(void *arg) {
   dns_job *j = arg;
#ifdef NET_TEST_HOOKS
   // A lookup that hangs, for the tests: *.hang.test takes 2 s.
   size_t n = strlen(j->host);
   if (n > 10 && strcmp(j->host + n - 10, ".hang.test") == 0) {
      struct timespec ts = {2, 0};
      nanosleep(&ts, NULL);
   }
#endif
   struct addrinfo *list = NULL;
   int gai = getaddrinfo(j->host, j->port, &dns_hints, &list);
   pthread_mutex_lock(&j->lock);
   j->list = list;
   j->gai = gai;
   pthread_mutex_unlock(&j->lock);
   ssize_t r = write(j->done[1], "x", 1);
   (void)r;
   dns_release(j);
}

static bool is_ip_literal(const char *host);

// getaddrinfo with the connection's deadline and cancellation. False with
// the error set.
static bool resolve(net_conn *c, const char *host, const char *port,
                    int64_t deadline, struct addrinfo **out) {
   int gai;
   dns_job *j = is_ip_literal(host) ? NULL : NET_CALLOC(1, sizeof(*j));
   if (j && pipe(j->done) != 0) {
      NET_FREE(j);
      j = NULL;
   }
   if (j) {
      pthread_mutex_init(&j->lock, NULL);
      j->refs = 2;
      snprintf(j->host, sizeof(j->host), "%s", host);
      snprintf(j->port, sizeof(j->port), "%s", port);
      fcntl(j->done[0], F_SETFD, FD_CLOEXEC);
      fcntl(j->done[1], F_SETFD, FD_CLOEXEC);
      if (!net_thread_start(dns_run, j)) {
         j->refs = 1;
         dns_release(j);
         j = NULL;
      }
   }
   if (!j) {
      // An address (nothing to look up), or no thread: resolve here.
      gai = getaddrinfo(host, port, &dns_hints, out);
   } else {
      for (;;) {
         if (atomic_load(&c->cancelled)) {
            NET_CONN_FAIL(c, NET_ERR_CANCELLED, "cancelled");
            dns_release(j);
            return false;
         }
         int timeout = -1;
         if (deadline >= 0) {
            int64_t left = deadline - net_now_ms();
            if (left <= 0) {
               NET_CONN_FAIL(c, NET_ERR_TIMEOUT, "%s: DNS lookup timed out",
                             host);
               dns_release(j);
               return false;
            }
            timeout = left > INT_MAX ? INT_MAX : (int)left;
         }
         struct pollfd p[2] = {{j->done[0], POLLIN, 0},
                               {c->wake[0], POLLIN, 0}};
         int r = poll(p, 2, timeout);
         if (r < 0 && errno != EINTR) {
            NET_CONN_FAIL(c, NET_ERR_DNS, "poll: %s", strerror(errno));
            dns_release(j);
            return false;
         }
         if (r > 0 && p[1].revents)
            drain_wake(c); // a wake-up while dialing means nothing yet
         if (r > 0 && p[0].revents)
            break;
      }
      pthread_mutex_lock(&j->lock);
      gai = j->gai;
      *out = j->list;
      j->list = NULL;
      pthread_mutex_unlock(&j->lock);
      dns_release(j);
   }
   if (gai != 0) {
      NET_CONN_FAIL(c, NET_ERR_DNS, "%s: %s", host, gai_strerror(gai));
      return false;
   }
   return true;
}

/* Connecting */

static bool dial_tcp(net_conn *c, const char *host, int port,
                     int64_t deadline) {
   char port_str[8];
   snprintf(port_str, sizeof(port_str), "%d", port);
   struct addrinfo *list = NULL;
   if (!resolve(c, host, port_str, deadline, &list))
      return false;

   int last_errno = 0;
   bool timed_out = false;
   for (struct addrinfo *a = list; a; a = a->ai_next) {
      int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
      if (fd < 0) {
         last_errno = errno;
         continue;
      }
      fcntl(fd, F_SETFD, FD_CLOEXEC);
      fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
      int one = 1;
      setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      c->fd = fd;
      if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
         freeaddrinfo(list);
         return true;
      }
      if (errno == EINPROGRESS) {
         int r;
         do // a wake-up while dialing means nothing yet
            r = poll_socket(c, POLLOUT, deadline);
         while (r == NET_WAKE);
         int so_error = 0;
         socklen_t len = sizeof(so_error);
         if (r > 0 &&
             getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) == 0 &&
             so_error == 0) {
            freeaddrinfo(list);
            return true;
         }
         if (r < 0) {
            close(fd);
            c->fd = -1;
            freeaddrinfo(list);
            return false; // cancelled; poll_socket set the error
         }
         timed_out = r == 0;
         last_errno = so_error;
      } else {
         last_errno = errno;
      }
      close(fd);
      c->fd = -1;
      if (timed_out)
         break;
   }
   freeaddrinfo(list);
   if (timed_out)
      NET_CONN_FAIL(c, NET_ERR_TIMEOUT, "connection timed out");
   else
      NET_CONN_FAIL(c, NET_ERR_CONNECT, "connect to %s:%d: %s", host, port,
                    strerror(last_errno ? last_errno : ECONNREFUSED));
   return false;
}

static bool is_ip_literal(const char *host) {
   unsigned char buf[16];
   return inet_pton(AF_INET, host, buf) == 1 ||
          inet_pton(AF_INET6, host, buf) == 1;
}

// Adds the certificates in pem to ctx's trusted store. Returns how many.
static int add_ca_pem(SSL_CTX *ctx, const char *pem) {
   if (!ssl.BIO_new_mem_buf || !ssl.BIO_free || !ssl.PEM_read_bio_X509 ||
       !ssl.X509_free || !ssl.SSL_CTX_get_cert_store || !ssl.X509_STORE_add_cert)
      return 0;
   size_t len = strlen(pem);
   BIO *bio = ssl.BIO_new_mem_buf(pem, len > INT_MAX ? INT_MAX : (int)len);
   if (!bio)
      return 0;
   X509_STORE *store = ssl.SSL_CTX_get_cert_store(ctx);
   int n = 0;
   X509 *x;
   while ((x = ssl.PEM_read_bio_X509(bio, NULL, NULL, NULL))) {
      ssl.X509_STORE_add_cert(store, x); // 0 for a duplicate: fine
      ssl.X509_free(x);
      n++;
   }
   ssl.BIO_free(bio);
   if (ssl.ERR_clear_error)
      ssl.ERR_clear_error(); // the end of the PEM text reads as an error
   return n;
}

static bool tls_start(net_conn *c, const char *host, const net_tls *opts,
                      int64_t deadline) {
   bool verify = !(opts && opts->insecure_skip_verify);
   pthread_once(&ssl_once, load_libssl);
   if (!ssl.loaded) {
      NET_CONN_FAIL(c, NET_ERR_TLS, "%s", ssl.error);
      return false;
   }

   c->ctx = ssl.SSL_CTX_new(ssl.TLS_client_method());
   if (!c->ctx) {
      NET_CONN_FAIL(c, NET_ERR_TLS, "TLS: cannot create context");
      return false;
   }
   if (ssl.SSL_CTX_set_min_proto_version)
      ssl.SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION);
   else
      ssl.SSL_CTX_ctrl(c->ctx, SSL_CTRL_SET_MIN_PROTO_VERSION, TLS1_2_VERSION,
                       NULL);
   ssl.SSL_CTX_ctrl(c->ctx, SSL_CTRL_MODE,
                    SSL_MODE_ENABLE_PARTIAL_WRITE |
                        SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER,
                    NULL);
   ssl.SSL_CTX_set_verify(c->ctx, verify ? SSL_VERIFY_PEER : 0, NULL);
   ssl.SSL_CTX_set_default_verify_paths(c->ctx);
   // For systems whose libssl was built with another default directory.
   static const char *const bundles[] = {
       "/etc/ssl/cert.pem",                      // BSDs, Alpine, macOS
       "/etc/ssl/certs/ca-certificates.crt",     // Debian, Ubuntu, Arch
       "/etc/pki/tls/certs/ca-bundle.crt",       // Fedora, RHEL
       "/etc/ssl/ca-bundle.pem",                 // openSUSE
       "/usr/local/share/certs/ca-root-nss.crt", // FreeBSD ca_root_nss
       NULL,
   };
   for (int i = 0; bundles[i]; i++) {
      if (access(bundles[i], R_OK) == 0)
         ssl.SSL_CTX_load_verify_locations(c->ctx, bundles[i], NULL);
   }
   if (ssl.ERR_clear_error)
      ssl.ERR_clear_error();

   c->ssl = ssl.SSL_new(c->ctx);
   if (!c->ssl || !ssl.SSL_set_fd(c->ssl, c->fd)) {
      NET_CONN_FAIL(c, NET_ERR_TLS, "TLS: cannot create connection");
      return false;
   }
   if (verify && opts && opts->ca_pem && add_ca_pem(c->ctx, opts->ca_pem) == 0) {
      NET_CONN_FAIL(c, NET_ERR_CERT,
                    "TLS: no certificate in ca_pem (or libssl can't read it)");
      return false;
   }

   if (is_ip_literal(host)) {
      // No SNI for addresses; the certificate must name the address.
      if (!verify) {
         // nothing to check
      } else if (!ssl.SSL_get0_param || !ssl.X509_VERIFY_PARAM_set1_ip_asc ||
          !ssl.X509_VERIFY_PARAM_set1_ip_asc(ssl.SSL_get0_param(c->ssl),
                                             host)) {
         NET_CONN_FAIL(c, NET_ERR_TLS,
                       "TLS: cannot verify an IP address with this libssl");
         return false;
      }
   } else {
      ssl.SSL_ctrl(c->ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME,
                   TLSEXT_NAMETYPE_host_name, (void *)host);
      if (verify && !ssl.SSL_set1_host(c->ssl, host)) {
         NET_CONN_FAIL(c, NET_ERR_TLS, "TLS: bad host name");
         return false;
      }
   }

   for (;;) {
      tls_prepare();
      int r = ssl.SSL_connect(c->ssl);
      if (r == 1)
         return true;
      short want = 0;
      long res = tls_result(c, r, &want);
      if (res != NET_CONN_AGAIN) {
         long verify = ssl.SSL_get_verify_result(c->ssl);
         if (verify != 0)
            NET_CONN_FAIL(c, NET_ERR_CERT, "TLS: certificate verify failed: %s",
                     ssl.X509_verify_cert_error_string
                         ? ssl.X509_verify_cert_error_string(verify)
                         : "see X509_V_ERR codes");
         else if (res == NET_CONN_EOF)
            NET_CONN_FAIL(c, NET_ERR_TLS,
                          "TLS: connection closed during the handshake");
         return false;
      }
      int ready;
      do
         ready = poll_socket(c, want, deadline);
      while (ready == NET_WAKE);
      if (ready == 0)
         NET_CONN_FAIL(c, NET_ERR_TIMEOUT, "TLS handshake timed out");
      if (ready <= 0)
         return false;
   }
}

bool net_conn_dial(net_conn *c, const char *host, int port, bool tls,
                   const net_tls *opts, int64_t deadline) {
   return dial_tcp(c, host, port, deadline) &&
          (!tls || tls_start(c, host, opts, deadline));
}
