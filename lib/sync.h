/* sync.h — threads and the tools to coordinate them: thread, mutex, rwlock,
 * once, cond, sema and waitgroup.
 *
 * Single-header, same pattern as base.h, but standalone: it does not need
 * base.h. In exactly ONE translation unit, before any other #include:
 *
 *     #define SYNC_IMPLEMENTATION
 *     #include "sync.h"
 *
 * Outside Windows and Apple the implementation defines _GNU_SOURCE for that
 * file (POSIX names such as clock_gettime, plus glibc's sem_clockwait),
 * unless you've already chosen a feature macro there. Link with -pthread
 * outside Windows.
 *
 * Every type except thread lives in place: initialise it, never copy it
 * afterwards, and _destroy it when no thread uses it any more. A zeroed
 * struct is not a valid initial state (on Apple, PTHREAD_MUTEX_INITIALIZER
 * is not all zeros), so either call its _init function or, for a mutex,
 * rwlock or once, use its static initialiser, which needs no _destroy:
 *
 *     static mutex table_lock = MUTEX_INIT;
 *
 * With strict -std=c11 on glibc, POSIX names such as pthread_rwlock_t are
 * hidden unless a feature macro is set before the first system header.
 * sync.h sets _POSIX_C_SOURCE itself in that mode, so include it before
 * other headers (or define _POSIX_C_SOURCE 200809L yourself, or use
 * -std=gnu11); otherwise it stops with an #error saying so.
 */

// The implementation's feature macros, ahead of every system header.
#if defined(SYNC_IMPLEMENTATION) && !defined(_WIN32)
#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE // pthread_cond_timedwait_relative_np
#endif
#elif !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // POSIX, plus sem_clockwait and CPU_COUNT on glibc
#endif
#endif

// Any file: strict ISO mode (-std=c11) shows no POSIX names at all, so
// asking for POSIX there only adds names. (In the default gnu modes, setting
// _POSIX_C_SOURCE would instead hide the BSD/GNU extras, so leave it alone.)
#if !defined(_WIN32) && !defined(__APPLE__) && defined(__STRICT_ANSI__) &&   \
   !defined(_POSIX_C_SOURCE) && !defined(_XOPEN_SOURCE) &&                    \
   !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

// >>header
#ifndef SYNC_H
#define SYNC_H

#include <stdbool.h>
#include <stdint.h>

#if !defined(_WIN32)
#include <pthread.h>
#endif
#if !defined(_WIN32) && !defined(__APPLE__)
#include <semaphore.h>
#endif

#if defined(__GLIBC__) && !defined(__USE_XOPEN2K)
#error "sync.h: POSIX names are hidden. Include sync.h before other headers, \
define _POSIX_C_SOURCE 200809L first, or compile with -std=gnu11."
#endif

// ---------------------------------------------------------------------------
// thread
// ---------------------------------------------------------------------------
// A thread is a plain handle, fine to copy. Every thread created must be
// joined or detached exactly once.
//
//   thread t;
//   if (!thread_create(&t, work, &job))
//      ...; // the OS refused (out of memory, process thread limit)
//   thread_join(&t);
//
// fn returns nothing: pass results back through arg.

typedef void (*thread_fn)(void *arg);

typedef struct {
#if defined(_WIN32)
   void *h; // HANDLE
#else
   pthread_t h;
#endif
} thread;

bool thread_create(thread *t, thread_fn fn, void *arg); // false on failure
void thread_join(thread *t);   // wait for it to finish, then release it
void thread_detach(thread *t); // let it run; it's released when it ends
void thread_yield(void);       // give the CPU to another ready thread
void thread_sleep_ms(uint32_t ms);

// Logical CPUs this process may run on, at least 1. On Linux this respects
// the affinity mask (taskset, cpusets), so it suits sizing a thread pool.
uint32_t cpu_count(void);

// Milliseconds on a clock that never jumps, unlike the wall clock. Only the
// difference between two readings means anything.
uint64_t now_ms(void);

// The scope macros below share this: run `lock`, then the block, then
// `unlock`. The inner one-pass loop is what makes `break` and `continue`
// unlock: they end the inner loop, and the outer loop's increment unlocks.
#define SYNC_SCOPE_(lock, unlock)                                              \
   for (int sync_scope_once_ = ((lock), 1); sync_scope_once_;                  \
        sync_scope_once_ = 0, (unlock))                                        \
      for (int sync_scope_body_ = 1; sync_scope_body_; sync_scope_body_ = 0)

// ---------------------------------------------------------------------------
// mutex — non-recursive: locking a mutex the same thread already holds
// deadlocks.
// ---------------------------------------------------------------------------

typedef struct {
#if defined(_WIN32)
   void *h; // SRWLOCK, kept opaque so this header needn't include windows.h
#else
   pthread_mutex_t h;
#endif
} mutex;

// Static initialiser: `static mutex m = MUTEX_INIT;` needs no mutex_init
// and no mutex_destroy.
#if defined(_WIN32)
#define MUTEX_INIT {0} // SRWLOCK_INIT
#else
#define MUTEX_INIT {PTHREAD_MUTEX_INITIALIZER}
#endif

void mutex_init(mutex *m);
void mutex_destroy(mutex *m);
void mutex_lock(mutex *m);
bool mutex_trylock(mutex *m); // true if acquired, never blocks
void mutex_unlock(mutex *m);

// Hold m for the duration of a block:
//   mutex_scope(&m) { ... }
// m is evaluated twice. Falling off the end, `break` and `continue` leave the
// block and unlock (so a `break` inside does not reach an enclosing loop);
// `return`, `goto` or longjmp out of the block do NOT unlock, so unlock by
// hand before those.
#define mutex_scope(m) SYNC_SCOPE_(mutex_lock(m), mutex_unlock(m))

// ---------------------------------------------------------------------------
// rwlock — any number of readers, or one writer. Worth it over a mutex only
// when reads far outnumber writes and take a while; for short critical
// sections a mutex is as fast or faster. Not recursive, and a read lock
// can't be upgraded to a write lock (unlock, then write_lock, then recheck).
// ---------------------------------------------------------------------------

typedef struct {
#if defined(_WIN32)
   void *h; // SRWLOCK, used in shared and exclusive modes
#else
   pthread_rwlock_t h;
#endif
} rwlock;

#if defined(_WIN32)
#define RWLOCK_INIT {0}
#else
#define RWLOCK_INIT {PTHREAD_RWLOCK_INITIALIZER}
#endif

void rwlock_init(rwlock *l);
void rwlock_destroy(rwlock *l);
void rwlock_read_lock(rwlock *l);
bool rwlock_read_trylock(rwlock *l); // true if acquired, never blocks
void rwlock_read_unlock(rwlock *l);
void rwlock_write_lock(rwlock *l);
bool rwlock_write_trylock(rwlock *l);
void rwlock_write_unlock(rwlock *l);

// As mutex_scope, holding l shared or exclusive for the block.
#define rwlock_read_scope(l)                                                   \
   SYNC_SCOPE_(rwlock_read_lock(l), rwlock_read_unlock(l))
#define rwlock_write_scope(l)                                                  \
   SYNC_SCOPE_(rwlock_write_lock(l), rwlock_write_unlock(l))

// ---------------------------------------------------------------------------
// once — run an initialisation exactly once, however many threads race to
// it. Callers that arrive while it is running wait until it has finished,
// so after once_call returns the work is done and visible to this thread.
//
//   static once tables_once = ONCE_INIT;
//   static void build_tables(void) { ... }
//   ...
//   once_call(&tables_once, build_tables);
//
// A once must be static-initialised with ONCE_INIT; there is no once_init.
// ---------------------------------------------------------------------------

typedef struct {
#if defined(_WIN32)
   void *h; // INIT_ONCE
#else
   pthread_once_t h;
#endif
} once;

#if defined(_WIN32)
#define ONCE_INIT {0} // INIT_ONCE_STATIC_INIT
#else
#define ONCE_INIT {PTHREAD_ONCE_INIT}
#endif

void once_call(once *o, void (*fn)(void));

// ---------------------------------------------------------------------------
// cond — condition variable. It has no state of its own: a signal with no
// thread waiting is lost. The state is your data, guarded by a mutex; the
// cond only tells waiters to look again. Wakeups may be spurious, so always
// wait in a loop:
//
//   mutex_lock(&m);
//   while (!ready)
//      cond_wait(&c, &m); // unlocks m while asleep, relocks before returning
//   ...
//   mutex_unlock(&m);
//
// No static initialiser: on Linux cond_init sets the cond to time its waits
// on the monotonic clock, which PTHREAD_COND_INITIALIZER can't express.
// ---------------------------------------------------------------------------

typedef struct {
#if defined(_WIN32)
   void *h; // CONDITION_VARIABLE
#else
   pthread_cond_t h;
#endif
} cond;

void cond_init(cond *c);
void cond_destroy(cond *c);
void cond_wait(cond *c, mutex *m); // m must be locked by the caller
// As cond_wait, but gives up after about ms milliseconds. Returns false on
// timeout. m is locked again on return either way. A true return can still
// be spurious: recheck the condition.
bool cond_wait_ms(cond *c, mutex *m, uint32_t ms);
void cond_signal(cond *c);    // wake one waiter
void cond_broadcast(cond *c); // wake every waiter

// ---------------------------------------------------------------------------
// sema — counting semaphore. Unlike a cond it remembers: post with no thread
// waiting raises the count, and the next wait takes it straight away.
//
//   sema_init(&s, 0)  — signal between threads: post = "done", wait = "until
//                       done"
//   sema_init(&s, n)  — allow at most n threads past wait at once
//
// Wraps the OS's own semaphore, whose wait is a single atomic operation
// when the count is above 0 and enters the kernel only to sleep:
//
//   Apple    dispatch_semaphore (unnamed POSIX sem_init fails there)
//   Windows  a Win32 semaphore
//   others   POSIX sem_t
//
// The count can't be read: any value would be stale by the time you looked.
// Names are sema_* because sem_* already belong to libc.
// ---------------------------------------------------------------------------

typedef struct {
#if defined(_WIN32)
   void *h; // HANDLE
#elif defined(__APPLE__)
   void *h; // dispatch_semaphore_t
#else
   sem_t h;
#endif
} sema;

void sema_init(sema *s, uint32_t initial);
void sema_destroy(sema *s);
void sema_wait(sema *s);    // block until count > 0, then decrement
bool sema_trywait(sema *s); // decrement if count > 0; never blocks
// As sema_wait, giving up after about ms milliseconds. False on timeout.
bool sema_wait_ms(sema *s, uint32_t ms);
void sema_post(sema *s);               // increment, waking one waiter
void sema_post_n(sema *s, uint32_t n); // add n, waking up to n waiters

// ---------------------------------------------------------------------------
// waitgroup — wait for a set of tasks to finish (Go's sync.WaitGroup).
// add(n) before starting n tasks, each task calls done once, and wait
// blocks until every one has.
//
//   waitgroup wg;
//   waitgroup_init(&wg);
//   for (int i = 0; i < n; i++) {
//      waitgroup_add(&wg, 1); // here, not in the worker: see below
//      thread_create(&t[i], work, &wg); // work ends with waitgroup_done
//   }
//   waitgroup_wait(&wg);
//
// Call add before starting the task, not inside it: otherwise wait can see
// a count of 0 and return before the task has even begun. The group can be
// reused once a wait has returned.
// ---------------------------------------------------------------------------

typedef struct {
   mutex m;
   cond c;
   uint32_t pending;
} waitgroup;

void waitgroup_init(waitgroup *wg);
void waitgroup_destroy(waitgroup *wg);
void waitgroup_add(waitgroup *wg, uint32_t n);
void waitgroup_done(waitgroup *wg); // asserts on more dones than adds
void waitgroup_wait(waitgroup *wg); // until pending is 0
// As waitgroup_wait, giving up after about ms milliseconds. False on timeout.
bool waitgroup_wait_ms(waitgroup *wg, uint32_t ms);

#endif // SYNC_H

// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------

// >>implementation
#ifdef SYNC_IMPLEMENTATION
// Once per translation unit, even when another header includes sync.h again.
#ifndef SYNC_IMPLEMENTED
#define SYNC_IMPLEMENTED

#include <assert.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <limits.h>
#include <process.h> // _beginthreadex
#include <windows.h>
#else
#include <errno.h>
#include <sched.h>  // sched_yield, sched_getaffinity
#include <time.h>
#include <unistd.h> // sysconf
#endif
#include <stdlib.h> // malloc, free
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif

// The opaque handles must be exactly the Win32 types they stand in for.
#if defined(_WIN32)
_Static_assert(sizeof(void *) == sizeof(SRWLOCK), "mutex.h vs SRWLOCK");
_Static_assert(sizeof(void *) == sizeof(CONDITION_VARIABLE),
               "cond.h vs CONDITION_VARIABLE");
_Static_assert(sizeof(void *) == sizeof(INIT_ONCE), "once.h vs INIT_ONCE");
#endif

// Check the return code of a call that only fails on misuse (a destroyed or
// uninitialised object, unlocking a mutex we don't hold, ...).
#define SYNC_CHECK(call)                                                       \
   do {                                                                        \
      int sync_rc_ = (call);                                                   \
      assert(sync_rc_ == 0 && #call);                                          \
      (void)sync_rc_;                                                          \
   } while (0)

// Only the POSIX timed waits (cond_wait_ms and sema_wait_ms outside Apple)
// take an absolute deadline; Windows and Apple take a relative timeout.
#if !defined(_WIN32) && !defined(__APPLE__)
// The time ms milliseconds after now on clock clk, as an absolute timespec.
static struct timespec sync_deadline(clockid_t clk, uint32_t ms) {
   struct timespec ts;
   SYNC_CHECK(clock_gettime(clk, &ts));
   ts.tv_sec += (time_t)(ms / 1000u);
   ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
   if (ts.tv_nsec >= 1000000000L) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000L;
   }
   return ts;
}
#endif

// -----------------------------------------------------------------------------
// thread
// -----------------------------------------------------------------------------

// fn and arg, handed to the new thread on the heap: both OSes give a start
// routine a single pointer, and its signature isn't thread_fn's.
typedef struct {
   thread_fn fn;
   void *arg;
} sync_thread_start;

#if defined(_WIN32)
static unsigned __stdcall sync_thread_main(void *p) {
#else
static void *sync_thread_main(void *p) {
#endif
   sync_thread_start st = *(sync_thread_start *)p;
   free(p);
   st.fn(st.arg);
   return 0;
}

bool thread_create(thread *t, thread_fn fn, void *arg) {
   sync_thread_start *st = malloc(sizeof *st);
   if (!st)
      return false;
   st->fn = fn;
   st->arg = arg;
#if defined(_WIN32)
   // _beginthreadex, not CreateThread, so the C runtime sets up its
   // per-thread state.
   uintptr_t h = _beginthreadex(NULL, 0, sync_thread_main, st, 0, NULL);
   if (!h) {
      free(st);
      return false;
   }
   t->h = (void *)h;
#else
   if (pthread_create(&t->h, NULL, sync_thread_main, st) != 0) {
      free(st);
      return false;
   }
#endif
   return true;
}

void thread_join(thread *t) {
#if defined(_WIN32)
   DWORD rc = WaitForSingleObject(t->h, INFINITE);
   assert(rc == WAIT_OBJECT_0 && "WaitForSingleObject");
   (void)rc;
   CloseHandle(t->h);
#else
   SYNC_CHECK(pthread_join(t->h, NULL));
#endif
}

void thread_detach(thread *t) {
#if defined(_WIN32)
   CloseHandle(t->h); // the thread keeps running; only our handle goes
#else
   SYNC_CHECK(pthread_detach(t->h));
#endif
}

void thread_yield(void) {
#if defined(_WIN32)
   SwitchToThread();
#else
   sched_yield();
#endif
}

void thread_sleep_ms(uint32_t ms) {
#if defined(_WIN32)
   Sleep(ms == INFINITE ? ms - 1 : ms);
#else
   struct timespec ts;
   ts.tv_sec = (time_t)(ms / 1000u);
   ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
   while (nanosleep(&ts, &ts) != 0 && errno == EINTR) // sleep the remainder
      ;
#endif
}

uint32_t cpu_count(void) {
#if defined(_WIN32)
   DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
   return n ? (uint32_t)n : 1;
#else
#if defined(__linux__) && defined(CPU_COUNT)
   cpu_set_t set;
   if (sched_getaffinity(0, sizeof set, &set) == 0 && CPU_COUNT(&set) > 0)
      return (uint32_t)CPU_COUNT(&set);
#endif
   long n = sysconf(_SC_NPROCESSORS_ONLN);
   return n > 0 ? (uint32_t)n : 1;
#endif
}

uint64_t now_ms(void) {
#if defined(_WIN32)
   return (uint64_t)GetTickCount64();
#else
   struct timespec ts;
   SYNC_CHECK(clock_gettime(CLOCK_MONOTONIC, &ts));
   return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

// -----------------------------------------------------------------------------
// mutex
// -----------------------------------------------------------------------------

void mutex_init(mutex *m) {
#if defined(_WIN32)
   InitializeSRWLock((PSRWLOCK)&m->h);
#else
   SYNC_CHECK(pthread_mutex_init(&m->h, NULL));
#endif
}

void mutex_destroy(mutex *m) {
#if defined(_WIN32)
   (void)m; // an SRWLOCK owns no resources
#else
   SYNC_CHECK(pthread_mutex_destroy(&m->h));
#endif
}

void mutex_lock(mutex *m) {
#if defined(_WIN32)
   AcquireSRWLockExclusive((PSRWLOCK)&m->h);
#else
   SYNC_CHECK(pthread_mutex_lock(&m->h));
#endif
}

bool mutex_trylock(mutex *m) {
#if defined(_WIN32)
   return TryAcquireSRWLockExclusive((PSRWLOCK)&m->h) != 0;
#else
   int rc = pthread_mutex_trylock(&m->h);
   assert((rc == 0 || rc == EBUSY) && "pthread_mutex_trylock");
   return rc == 0;
#endif
}

void mutex_unlock(mutex *m) {
#if defined(_WIN32)
   ReleaseSRWLockExclusive((PSRWLOCK)&m->h);
#else
   SYNC_CHECK(pthread_mutex_unlock(&m->h));
#endif
}

// -----------------------------------------------------------------------------
// rwlock
// -----------------------------------------------------------------------------

void rwlock_init(rwlock *l) {
#if defined(_WIN32)
   InitializeSRWLock((PSRWLOCK)&l->h);
#else
   SYNC_CHECK(pthread_rwlock_init(&l->h, NULL));
#endif
}

void rwlock_destroy(rwlock *l) {
#if defined(_WIN32)
   (void)l;
#else
   SYNC_CHECK(pthread_rwlock_destroy(&l->h));
#endif
}

void rwlock_read_lock(rwlock *l) {
#if defined(_WIN32)
   AcquireSRWLockShared((PSRWLOCK)&l->h);
#else
   int rc;
   // EAGAIN: the implementation's reader count is momentarily full
   while ((rc = pthread_rwlock_rdlock(&l->h)) == EAGAIN)
      sched_yield();
   assert(rc == 0 && "pthread_rwlock_rdlock");
#endif
}

bool rwlock_read_trylock(rwlock *l) {
#if defined(_WIN32)
   return TryAcquireSRWLockShared((PSRWLOCK)&l->h) != 0;
#else
   int rc = pthread_rwlock_tryrdlock(&l->h);
   assert((rc == 0 || rc == EBUSY || rc == EAGAIN) && "pthread_rwlock_tryrdlock");
   return rc == 0;
#endif
}

void rwlock_read_unlock(rwlock *l) {
#if defined(_WIN32)
   ReleaseSRWLockShared((PSRWLOCK)&l->h);
#else
   SYNC_CHECK(pthread_rwlock_unlock(&l->h));
#endif
}

void rwlock_write_lock(rwlock *l) {
#if defined(_WIN32)
   AcquireSRWLockExclusive((PSRWLOCK)&l->h);
#else
   SYNC_CHECK(pthread_rwlock_wrlock(&l->h));
#endif
}

bool rwlock_write_trylock(rwlock *l) {
#if defined(_WIN32)
   return TryAcquireSRWLockExclusive((PSRWLOCK)&l->h) != 0;
#else
   int rc = pthread_rwlock_trywrlock(&l->h);
   assert((rc == 0 || rc == EBUSY) && "pthread_rwlock_trywrlock");
   return rc == 0;
#endif
}

void rwlock_write_unlock(rwlock *l) {
#if defined(_WIN32)
   ReleaseSRWLockExclusive((PSRWLOCK)&l->h);
#else
   SYNC_CHECK(pthread_rwlock_unlock(&l->h));
#endif
}

// -----------------------------------------------------------------------------
// once
// -----------------------------------------------------------------------------

#if defined(_WIN32)
// fn travels to the callback inside a struct: ISO C has no conversion
// between function and object pointers.
typedef struct {
   void (*fn)(void);
} sync_once_fn;

static BOOL CALLBACK sync_once_main(PINIT_ONCE io, PVOID param, PVOID *ctx) {
   (void)io;
   (void)ctx;
   ((sync_once_fn *)param)->fn();
   return TRUE;
}
#endif

void once_call(once *o, void (*fn)(void)) {
#if defined(_WIN32)
   sync_once_fn w = {fn};
   BOOL ok = InitOnceExecuteOnce((PINIT_ONCE)&o->h, sync_once_main, &w, NULL);
   assert(ok && "InitOnceExecuteOnce");
   (void)ok;
#else
   SYNC_CHECK(pthread_once(&o->h, fn));
#endif
}

// -----------------------------------------------------------------------------
// cond
// -----------------------------------------------------------------------------

void cond_init(cond *c) {
#if defined(_WIN32)
   InitializeConditionVariable((PCONDITION_VARIABLE)&c->h);
#elif defined(__APPLE__)
   // Apple has no pthread_condattr_setclock; cond_wait_ms uses the relative
   // wait instead, which is immune to wall-clock changes anyway.
   SYNC_CHECK(pthread_cond_init(&c->h, NULL));
#else
   // Time the waits against CLOCK_MONOTONIC, so setting the system clock
   // can't stretch or cut short a cond_wait_ms.
   pthread_condattr_t attr;
   SYNC_CHECK(pthread_condattr_init(&attr));
   SYNC_CHECK(pthread_condattr_setclock(&attr, CLOCK_MONOTONIC));
   SYNC_CHECK(pthread_cond_init(&c->h, &attr));
   SYNC_CHECK(pthread_condattr_destroy(&attr));
#endif
}

void cond_destroy(cond *c) {
#if defined(_WIN32)
   (void)c; // a CONDITION_VARIABLE owns no resources
#else
   SYNC_CHECK(pthread_cond_destroy(&c->h));
#endif
}

void cond_wait(cond *c, mutex *m) {
#if defined(_WIN32)
   BOOL ok = SleepConditionVariableSRW((PCONDITION_VARIABLE)&c->h,
                                       (PSRWLOCK)&m->h, INFINITE, 0);
   assert(ok && "SleepConditionVariableSRW");
   (void)ok;
#else
   SYNC_CHECK(pthread_cond_wait(&c->h, &m->h));
#endif
}

bool cond_wait_ms(cond *c, mutex *m, uint32_t ms) {
#if defined(_WIN32)
   if (ms == INFINITE) // INFINITE is UINT32_MAX: keep it a finite wait
      ms--;
   if (SleepConditionVariableSRW((PCONDITION_VARIABLE)&c->h, (PSRWLOCK)&m->h,
                                 ms, 0))
      return true;
   assert(GetLastError() == ERROR_TIMEOUT && "SleepConditionVariableSRW");
   return false;
#elif defined(__APPLE__)
   struct timespec rel;
   rel.tv_sec = (time_t)(ms / 1000u);
   rel.tv_nsec = (long)(ms % 1000u) * 1000000L;
   int rc = pthread_cond_timedwait_relative_np(&c->h, &m->h, &rel);
   assert((rc == 0 || rc == ETIMEDOUT) && "pthread_cond_timedwait");
   return rc == 0;
#else
   struct timespec ts = sync_deadline(CLOCK_MONOTONIC, ms);
   int rc = pthread_cond_timedwait(&c->h, &m->h, &ts);
   assert((rc == 0 || rc == ETIMEDOUT) && "pthread_cond_timedwait");
   return rc == 0;
#endif
}

void cond_signal(cond *c) {
#if defined(_WIN32)
   WakeConditionVariable((PCONDITION_VARIABLE)&c->h);
#else
   SYNC_CHECK(pthread_cond_signal(&c->h));
#endif
}

void cond_broadcast(cond *c) {
#if defined(_WIN32)
   WakeAllConditionVariable((PCONDITION_VARIABLE)&c->h);
#else
   SYNC_CHECK(pthread_cond_broadcast(&c->h));
#endif
}

// -----------------------------------------------------------------------------
// sema
// -----------------------------------------------------------------------------

#if defined(_WIN32)

void sema_init(sema *s, uint32_t initial) {
   assert(initial <= LONG_MAX && "sema initial count");
   s->h = CreateSemaphoreW(NULL, (LONG)initial, LONG_MAX, NULL);
   assert(s->h && "CreateSemaphoreW");
}

void sema_destroy(sema *s) {
   BOOL ok = CloseHandle(s->h);
   assert(ok && "CloseHandle");
   (void)ok;
}

void sema_wait(sema *s) {
   DWORD rc = WaitForSingleObject(s->h, INFINITE);
   assert(rc == WAIT_OBJECT_0 && "WaitForSingleObject");
   (void)rc;
}

bool sema_wait_ms(sema *s, uint32_t ms) {
   if (ms == INFINITE) // INFINITE is UINT32_MAX: keep it a finite wait
      ms--;
   DWORD rc = WaitForSingleObject(s->h, ms);
   assert((rc == WAIT_OBJECT_0 || rc == WAIT_TIMEOUT) && "WaitForSingleObject");
   return rc == WAIT_OBJECT_0;
}

bool sema_trywait(sema *s) { return sema_wait_ms(s, 0); }

void sema_post_n(sema *s, uint32_t n) {
   if (n == 0)
      return;
   assert(n <= LONG_MAX && "sema_post_n");
   BOOL ok = ReleaseSemaphore(s->h, (LONG)n, NULL);
   assert(ok && "ReleaseSemaphore: count overflow");
   (void)ok;
}

#elif defined(__APPLE__)

#define SYNC_DSEMA(s) ((dispatch_semaphore_t)(s)->h)

void sema_init(sema *s, uint32_t initial) {
   // Start at 0 and post the initial count: libdispatch aborts if a
   // semaphore is released while its count is below the value it was
   // created with, which sema_destroy after unbalanced waits would do.
   s->h = dispatch_semaphore_create(0);
   assert(s->h && "dispatch_semaphore_create");
   sema_post_n(s, initial);
}

void sema_destroy(sema *s) { dispatch_release(SYNC_DSEMA(s)); }

void sema_wait(sema *s) {
   dispatch_semaphore_wait(SYNC_DSEMA(s), DISPATCH_TIME_FOREVER);
}

bool sema_wait_ms(sema *s, uint32_t ms) {
   dispatch_time_t t =
      dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * (int64_t)NSEC_PER_MSEC);
   return dispatch_semaphore_wait(SYNC_DSEMA(s), t) == 0;
}

bool sema_trywait(sema *s) {
   return dispatch_semaphore_wait(SYNC_DSEMA(s), DISPATCH_TIME_NOW) == 0;
}

void sema_post_n(sema *s, uint32_t n) {
   while (n--)
      dispatch_semaphore_signal(SYNC_DSEMA(s));
}

#undef SYNC_DSEMA

#else // POSIX sem_t

void sema_init(sema *s, uint32_t initial) {
   SYNC_CHECK(sem_init(&s->h, 0, initial)); // 0: shared between threads only
}

void sema_destroy(sema *s) { SYNC_CHECK(sem_destroy(&s->h)); }

void sema_wait(sema *s) {
   int rc;
   while ((rc = sem_wait(&s->h)) != 0 && errno == EINTR) // a signal handler ran
      ;
   assert(rc == 0 && "sem_wait");
}

bool sema_wait_ms(sema *s, uint32_t ms) {
   // An absolute deadline, so retrying after EINTR doesn't extend the wait.
   // glibc 2.30+ can time it on CLOCK_MONOTONIC; elsewhere sem_timedwait
   // only takes CLOCK_REALTIME, so setting the system clock moves it.
#if defined(__GLIBC__) && defined(__USE_GNU) &&                               \
   (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
   struct timespec ts = sync_deadline(CLOCK_MONOTONIC, ms);
#define SYNC_SEM_TIMEDWAIT(s, ts) sem_clockwait((s), CLOCK_MONOTONIC, (ts))
#else
   struct timespec ts = sync_deadline(CLOCK_REALTIME, ms);
#define SYNC_SEM_TIMEDWAIT(s, ts) sem_timedwait((s), (ts))
#endif
   int rc;
   while ((rc = SYNC_SEM_TIMEDWAIT(&s->h, &ts)) != 0 && errno == EINTR)
      ;
#undef SYNC_SEM_TIMEDWAIT
   assert((rc == 0 || errno == ETIMEDOUT) && "sem_timedwait");
   return rc == 0;
}

bool sema_trywait(sema *s) {
   int rc;
   while ((rc = sem_trywait(&s->h)) != 0 && errno == EINTR)
      ;
   assert((rc == 0 || errno == EAGAIN) && "sem_trywait");
   return rc == 0;
}

void sema_post_n(sema *s, uint32_t n) {
   while (n--)
      SYNC_CHECK(sem_post(&s->h)); // fails only past SEM_VALUE_MAX
}

#endif

void sema_post(sema *s) { sema_post_n(s, 1); }

// -----------------------------------------------------------------------------
// waitgroup
// -----------------------------------------------------------------------------

void waitgroup_init(waitgroup *wg) {
   mutex_init(&wg->m);
   cond_init(&wg->c);
   wg->pending = 0;
}

void waitgroup_destroy(waitgroup *wg) {
   cond_destroy(&wg->c);
   mutex_destroy(&wg->m);
}

void waitgroup_add(waitgroup *wg, uint32_t n) {
   mutex_lock(&wg->m);
   assert(wg->pending <= UINT32_MAX - n && "waitgroup count overflow");
   wg->pending += n;
   mutex_unlock(&wg->m);
}

void waitgroup_done(waitgroup *wg) {
   mutex_lock(&wg->m);
   assert(wg->pending > 0 && "waitgroup_done without a matching add");
   if (--wg->pending == 0)
      // Broadcast while still holding the mutex: a waiter may return and
      // destroy the group as soon as it can see pending == 0, so the cond
      // must not be touched after the unlock.
      cond_broadcast(&wg->c);
   mutex_unlock(&wg->m);
}

void waitgroup_wait(waitgroup *wg) {
   mutex_lock(&wg->m);
   while (wg->pending > 0)
      cond_wait(&wg->c, &wg->m);
   mutex_unlock(&wg->m);
}

bool waitgroup_wait_ms(waitgroup *wg, uint32_t ms) {
   // One deadline for the whole call, so spurious wakeups don't restart it.
   uint64_t deadline = now_ms() + ms;
   mutex_lock(&wg->m);
   while (wg->pending > 0) {
      uint64_t now = now_ms();
      if (now >= deadline)
         break;
      cond_wait_ms(&wg->c, &wg->m, (uint32_t)(deadline - now));
   }
   bool ok = wg->pending == 0;
   mutex_unlock(&wg->m);
   return ok;
}

#undef SYNC_CHECK

#endif // SYNC_IMPLEMENTED
#endif // SYNC_IMPLEMENTATION
