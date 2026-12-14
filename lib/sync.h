/* sync.h — mutex, condition variable and counting semaphore.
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
 * Every type here lives in place: initialise it with its _init function,
 * never copy it afterwards, and _destroy it when no thread uses it any more.
 * (Unlike arena or list, a zeroed struct is not a valid initial state: on
 * Apple, PTHREAD_MUTEX_INITIALIZER is not all zeros.)
 */

// The implementation's feature macros, ahead of every system header.
#if defined(SYNC_IMPLEMENTATION) && !defined(_WIN32)
#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE // pthread_cond_timedwait_relative_np
#endif
#elif !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // POSIX, plus sem_clockwait on glibc
#endif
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
//
// The inner one-pass loop is what makes `break` unlock: it ends the inner
// loop, and the outer loop's increment then runs mutex_unlock.
#define mutex_scope(m)                                                         \
   for (int mutex_scope_once_ = (mutex_lock(m), 1); mutex_scope_once_;        \
        mutex_scope_once_ = 0, mutex_unlock(m))                                \
      for (int mutex_scope_body_ = 1; mutex_scope_body_; mutex_scope_body_ = 0)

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
#include <windows.h>
#else
#include <errno.h>
#include <time.h>
#endif
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif

// The opaque handles must be exactly the Win32 types they stand in for.
#if defined(_WIN32)
_Static_assert(sizeof(void *) == sizeof(SRWLOCK), "mutex.h vs SRWLOCK");
_Static_assert(sizeof(void *) == sizeof(CONDITION_VARIABLE),
               "cond.h vs CONDITION_VARIABLE");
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

#undef SYNC_CHECK

#endif // SYNC_IMPLEMENTED
#endif // SYNC_IMPLEMENTATION
