/* net_sys.h — the little the net library needs from the OS besides
 * networking: mutexes, detached threads, a monotonic clock, random bytes.
 * Internal.
 */

#ifndef NET_SYS_H
#define NET_SYS_H

#include "net_internal.h"
#include "net.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef CRITICAL_SECTION net_mutex;
// A lock and condition that need no init call, for globals.
typedef SRWLOCK net_slock;
typedef CONDITION_VARIABLE net_scond;
#define NET_SLOCK_INIT SRWLOCK_INIT
#define NET_SCOND_INIT CONDITION_VARIABLE_INIT
#else
#include <pthread.h>
typedef pthread_mutex_t net_mutex;
typedef pthread_mutex_t net_slock;
typedef pthread_cond_t net_scond;
#define NET_SLOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define NET_SCOND_INIT PTHREAD_COND_INITIALIZER
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define NET_THREAD_LOCAL __declspec(thread)
#else
#define NET_THREAD_LOCAL _Thread_local
#endif

NET_INTERNAL void net_mutex_init(net_mutex *m);
NET_INTERNAL void net_mutex_destroy(net_mutex *m);
NET_INTERNAL void net_mutex_lock(net_mutex *m);
NET_INTERNAL void net_mutex_unlock(net_mutex *m);

NET_INTERNAL void net_slock_lock(net_slock *l);
NET_INTERNAL void net_slock_unlock(net_slock *l);
// Waits with l held until a broadcast or deadline (net_now_ms; -1: none).
// May wake early: callers loop on their condition.
NET_INTERNAL void net_scond_wait(net_scond *c, net_slock *l, int64_t deadline);
NET_INTERNAL void net_scond_broadcast(net_scond *c);

// Runs fn(arg) on a new detached thread, with SIGPIPE blocked on POSIX.
NET_INTERNAL bool net_thread_start(void (*fn)(void *), void *arg);

NET_INTERNAL int64_t net_now_ms(void);
// From the OS's random source; good enough for masks and nonces.
NET_INTERNAL void net_random(void *out, size_t n);

// Fills in *e: code (NET_ERR_*; 0 becomes NET_ERR_CLOSED, so *e always
// reads as a failure) and a printf-style message.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
NET_INTERNAL void net_error_set(net_error *e, int code, const char *fmt, ...);

// NULL-terminated string lists, copied for the network thread. *ok becomes
// false when out of memory.
NET_INTERNAL char **net_strv_copy(const char *const *list, bool *ok);
NET_INTERNAL void net_strv_free(char **list);

#endif
