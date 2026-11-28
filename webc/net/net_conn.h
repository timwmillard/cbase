/* net_conn.h — the core: one TCP connection, optionally TLS, with the OS's
 * TLS and certificate store. Internal to the net library.
 *
 * A connection is driven by one network thread: dial, then read / write,
 * which never block, and wait, which blocks until the socket is ready, the
 * deadline passes or another thread calls net_conn_wake. net_conn_wake and
 * net_conn_cancel are the only functions other threads may call, and only
 * until net_conn_free.
 *
 * Deadlines are net_now_ms() values; -1 means none.
 */

#ifndef NET_CONN_H
#define NET_CONN_H

#include "net_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "net.h"

typedef struct net_conn net_conn;

// Results of read and write besides a byte count.
enum { NET_CONN_AGAIN = 0, NET_CONN_ERR = -1, NET_CONN_EOF = -2 };

// net_conn_code after net_conn_cancel; never passed to a callback.
#define NET_ERR_CANCELLED (-1)

// Backends: records why the call failed, as a NET_ERR_* code (net.h) and a
// message. Each backend's struct has `int code` and `char error[256]`.
#define NET_CONN_FAIL(c, err, ...)                                             \
   ((c)->code = (err),                                                        \
    (void)snprintf((c)->error, sizeof((c)->error), __VA_ARGS__))

// Events for wait.
enum { NET_READ = 1, NET_WRITE = 2, NET_WAKE = 4 };

NET_INTERNAL net_conn *net_conn_new(void);

// Resolves host and connects, then does the TLS handshake and verifies the
// certificate against host when tls is set, with opts (may be NULL; must
// outlive the connection). False with net_conn_error set.
NET_INTERNAL bool net_conn_dial(net_conn *c, const char *host, int port,
                                bool tls, const net_tls *opts,
                                int64_t deadline);

// The backends that take certificates as DER (libssl reads PEM itself).
#if (defined(__APPLE__) && !defined(NET_BACKEND_UNIX)) || defined(_WIN32)
#define NET_CONN_DER_CERTS
// The next certificate in a PEM text, as DER: *der (malloc'd, *len bytes)
// and *pem moves past it. False when there are no more, or out of memory.
NET_INTERNAL bool net_pem_next(const char **pem, unsigned char **der,
                               size_t *len);
#endif

// > 0: bytes read. NET_CONN_AGAIN: nothing yet, wait for NET_READ. NET_CONN_EOF: the
// peer closed the connection. NET_CONN_ERR: see net_conn_error.
NET_INTERNAL long net_conn_read(net_conn *c, void *buf, size_t n);
// > 0: bytes taken. NET_CONN_AGAIN: wait for NET_WRITE. NET_CONN_ERR.
NET_INTERNAL long net_conn_write(net_conn *c, const void *buf, size_t n);

// Waits for any of events (NET_READ, NET_WRITE). Returns the events that are
// ready, possibly with NET_WAKE, 0 at the deadline, or NET_CONN_ERR when the
// connection was cancelled or poll itself failed. A ready event means "try
// the call again", not that it will move bytes.
NET_INTERNAL int net_conn_wait(net_conn *c, int events, int64_t deadline);

// Any thread: makes the current or next wait return NET_WAKE.
NET_INTERNAL void net_conn_wake(net_conn *c);
// Any thread: makes dial and wait fail with "cancelled" from now on.
NET_INTERNAL void net_conn_cancel(net_conn *c);

// Blocking helpers for request / response phases, on top of the above;
// wake-ups are ignored. write_all: false on error or at the deadline
// ("timed out"). read_some: > 0, NET_CONN_EOF or NET_CONN_ERR (also at the deadline).
NET_INTERNAL bool net_conn_write_all(net_conn *c, const void *buf, size_t n,
                        int64_t deadline);
NET_INTERNAL long net_conn_read_some(net_conn *c, void *buf, size_t n,
                                     int64_t deadline);

// Why the last call failed: a message and a NET_ERR_* code.
NET_INTERNAL const char *net_conn_error(const net_conn *c);
NET_INTERNAL int net_conn_code(const net_conn *c);

NET_INTERNAL void net_conn_free(net_conn *c);

#endif
