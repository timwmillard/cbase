#define SYNC_IMPLEMENTATION
#include "sync.h"

#include <stdio.h>
#include <stdlib.h>

#define COLOR_GREEN "\033[32m"
#define COLOR_RED   "\033[31m"
#define COLOR_BOLD  "\033[1m"
#define COLOR_RESET "\033[0m"

#define PASS(name) printf(COLOR_GREEN "  PASS" COLOR_RESET " %s\n", name)

static int _failed = 0;

/* ASSERT(expr, fmt, ...): on failure prints the owning test_name (an in-scope
 * string each test declares) plus a printf-style message and the expression. */
#define ASSERT(expr, ...)                                                      \
   do {                                                                        \
      if (!(expr)) {                                                           \
         printf(COLOR_RED "  FAIL" COLOR_RESET " %s:%d [%s] ", __FILE__,       \
                __LINE__, test_name);                                          \
         printf(__VA_ARGS__);                                                  \
         printf(" (%s)\n", #expr);                                             \
         _failed++;                                                            \
      }                                                                        \
   } while (0)

#define NTHREADS 8

/* Start n threads running fn(arg) and wait for them all. */
static void run_threads(int n, thread_fn fn, void *arg) {
   thread t[NTHREADS];
   for (int i = 0; i < n; i++)
      if (!thread_create(&t[i], fn, arg))
         abort();
   for (int i = 0; i < n; i++)
      thread_join(&t[i]);
}

/* The semaphore's count, found by taking it to 0 (the count isn't readable
 * otherwise). Leaves the semaphore at 0. */
static uint32_t sema_drain(sema *s) {
   uint32_t n = 0;
   while (sema_trywait(s))
      n++;
   return n;
}

/* ================================================================== */
/* thread                                                             */
/* ================================================================== */

static void set_flag(void *arg) { *(int *)arg = 42; }

void test_thread_join(void) {
   const char *test_name = "thread_create/join";
   int flag = 0;
   thread t;
   ASSERT(thread_create(&t, set_flag, &flag), "created");
   thread_join(&t);
   ASSERT(flag == 42, "thread ran before join returned: flag = %d", flag);
   PASS(test_name);
}

static void post_when_done(void *arg) {
   thread_yield();
   sema_post(arg);
}

void test_thread_detach(void) {
   const char *test_name = "thread_detach";
   sema done;
   sema_init(&done, 0);
   thread t;
   ASSERT(thread_create(&t, post_when_done, &done), "created");
   thread_detach(&t);
   ASSERT(sema_wait_ms(&done, 5000), "detached thread ran to the end");
   sema_destroy(&done);
   PASS(test_name);
}

void test_thread_time(void) {
   const char *test_name = "thread_sleep_ms/now_ms/cpu_count";
   uint64_t t0 = now_ms();
   thread_sleep_ms(30);
   uint64_t dt = now_ms() - t0;
   ASSERT(dt >= 25 && dt < 1000, "slept %llu ms", (unsigned long long)dt);
   ASSERT(now_ms() >= t0, "now_ms never goes back");
   uint32_t n = cpu_count();
   ASSERT(n >= 1 && n < 100000, "cpu_count = %u", n);
   PASS(test_name);
}

/* ================================================================== */
/* mutex                                                              */
/* ================================================================== */

/* Unsynchronised, NTHREADS * ITERS increments would lose updates. */
#define ITERS 100000

typedef struct {
   mutex m;
   long n;
} counter;

static void count_up(void *arg) {
   counter *c = arg;
   for (int i = 0; i < ITERS; i++) {
      mutex_lock(&c->m);
      c->n++;
      mutex_unlock(&c->m);
   }
}

void test_mutex_excludes(void) {
   const char *test_name = "mutex excludes";
   counter c = {.n = 0};
   mutex_init(&c.m);
   run_threads(NTHREADS, count_up, &c);
   ASSERT(c.n == (long)NTHREADS * ITERS, "n = %ld", c.n);
   mutex_destroy(&c.m);
   PASS(test_name);
}

/* MUTEX_INIT: no mutex_init, no mutex_destroy. */
static counter static_counter = {MUTEX_INIT, 0};

void test_mutex_static_init(void) {
   const char *test_name = "MUTEX_INIT";
   run_threads(NTHREADS, count_up, &static_counter);
   ASSERT(static_counter.n == (long)NTHREADS * ITERS, "n = %ld",
          static_counter.n);
   PASS(test_name);
}

/* Whether another thread could take a lock. A thread must not exit holding
 * a lock, so the helper releases it again if it got it. */
typedef struct {
   mutex *m;
   rwlock *l;
   enum { TRY_MUTEX, TRY_READ, TRY_WRITE } kind;
   bool got;
} try_probe;

static void try_lock_probe(void *arg) {
   try_probe *p = arg;
   switch (p->kind) {
   case TRY_MUTEX:
      if ((p->got = mutex_trylock(p->m)))
         mutex_unlock(p->m);
      break;
   case TRY_READ:
      if ((p->got = rwlock_read_trylock(p->l)))
         rwlock_read_unlock(p->l);
      break;
   case TRY_WRITE:
      if ((p->got = rwlock_write_trylock(p->l)))
         rwlock_write_unlock(p->l);
      break;
   }
}

/* Run the probe on another thread: trying a lock the calling thread already
 * holds is undefined for pthread. */
static bool other_thread_can(try_probe p) {
   thread t;
   if (!thread_create(&t, try_lock_probe, &p))
      abort();
   thread_join(&t);
   return p.got;
}

void test_mutex_trylock(void) {
   const char *test_name = "mutex_trylock";
   mutex m;
   mutex_init(&m);
   try_probe p = {.m = &m, .kind = TRY_MUTEX};

   ASSERT(mutex_trylock(&m), "free mutex is acquired");
   ASSERT(!other_thread_can(p), "held mutex is not acquired");
   mutex_unlock(&m);
   ASSERT(other_thread_can(p), "released mutex is acquired");

   mutex_destroy(&m);
   PASS(test_name);
}

/* Each way out of a mutex_scope block (other than return/goto) unlocks. */
void test_mutex_scope(void) {
   const char *test_name = "mutex_scope";
   mutex m;
   mutex_init(&m);
   int body = 0;

   mutex_scope(&m) { body++; }
   ASSERT(body == 1, "body runs once");
   ASSERT(mutex_trylock(&m), "unlocked after the block");
   mutex_unlock(&m);

   mutex_scope(&m) {
      body++;
      break;
   }
   ASSERT(body == 2, "body runs up to break");
   ASSERT(mutex_trylock(&m), "unlocked after break");
   mutex_unlock(&m);

   mutex_scope(&m) {
      body++;
      continue;
   }
   ASSERT(body == 3, "body runs up to continue");
   ASSERT(mutex_trylock(&m), "unlocked after continue");
   mutex_unlock(&m);

   /* break inside the scope leaves only the scope, not an enclosing loop */
   int laps = 0;
   for (int i = 0; i < 3; i++) {
      mutex_scope(&m) { break; }
      laps++;
   }
   ASSERT(laps == 3, "enclosing loop ran %d laps", laps);
   ASSERT(mutex_trylock(&m), "unlocked after the loop");
   mutex_unlock(&m);

   mutex_destroy(&m);
   PASS(test_name);
}

/* ================================================================== */
/* rwlock                                                             */
/* ================================================================== */

void test_rwlock_modes(void) {
   const char *test_name = "rwlock read/write exclusion";
   rwlock l;
   rwlock_init(&l);
   try_probe rd = {.l = &l, .kind = TRY_READ};
   try_probe wr = {.l = &l, .kind = TRY_WRITE};

   ASSERT(other_thread_can(rd) && other_thread_can(wr), "free: both succeed");

   rwlock_read_lock(&l);
   ASSERT(other_thread_can(rd), "readers share");
   ASSERT(!other_thread_can(wr), "a reader keeps writers out");
   rwlock_read_unlock(&l);

   rwlock_write_lock(&l);
   ASSERT(!other_thread_can(rd), "a writer keeps readers out");
   ASSERT(!other_thread_can(wr), "a writer keeps writers out");
   rwlock_write_unlock(&l);

   ASSERT(rwlock_write_trylock(&l), "free again after write_unlock");
   rwlock_write_unlock(&l);

   rwlock_read_scope(&l) { ASSERT(!other_thread_can(wr), "read scope holds"); }
   rwlock_write_scope(&l) { ASSERT(!other_thread_can(rd), "write scope holds"); }
   ASSERT(other_thread_can(wr), "scopes released");

   rwlock_destroy(&l);
   PASS(test_name);
}

/* Writers keep a == b; a reader under the read lock must never see them
 * differ. RWLOCK_INIT exercises the static initialiser too. */
#define PAIR_ITERS 20000

static struct {
   rwlock l;
   long a, b;
   int torn;
} pair = {RWLOCK_INIT, 0, 0, 0};

static void pair_worker(void *arg) {
   int writer = *(int *)arg;
   for (int i = 0; i < PAIR_ITERS; i++) {
      if (writer && i % 8 == 0) {
         rwlock_write_scope(&pair.l) {
            pair.a++;
            thread_yield(); /* widen the window a torn read would need */
            pair.b++;
         }
      } else {
         rwlock_read_scope(&pair.l) {
            if (pair.a != pair.b)
               pair.torn++; /* racy count, but any nonzero is a failure */
         }
      }
   }
}

void test_rwlock_consistency(void) {
   const char *test_name = "rwlock readers see whole writes";
   int roles[NTHREADS];
   thread t[NTHREADS];
   for (int i = 0; i < NTHREADS; i++) {
      roles[i] = i < 2; /* 2 writers, the rest readers */
      thread_create(&t[i], pair_worker, &roles[i]);
   }
   for (int i = 0; i < NTHREADS; i++)
      thread_join(&t[i]);
   ASSERT(pair.torn == 0, "%d torn reads", pair.torn);
   ASSERT(pair.a == pair.b && pair.a == 2 * PAIR_ITERS / 8, "a = %ld, b = %ld",
          pair.a, pair.b);
   PASS(test_name);
}

/* ================================================================== */
/* once                                                               */
/* ================================================================== */

static once init_once = ONCE_INIT;
static int init_runs = 0;
static int init_value = 0;

static void slow_init(void) {
   init_runs++;
   thread_sleep_ms(20); /* latecomers must wait, not skip ahead */
   init_value = 99;
}

static mutex early_lock = MUTEX_INIT;

static void call_init(void *arg) {
   once_call(&init_once, slow_init);
   if (init_value != 99) /* once_call returned before the work was done */
      mutex_scope(&early_lock) { ++*(int *)arg; }
}

void test_once(void) {
   const char *test_name = "once_call";
   int early = 0;
   run_threads(NTHREADS, call_init, &early);
   ASSERT(init_runs == 1, "ran %d times", init_runs);
   ASSERT(early == 0, "%d callers returned before init finished", early);
   once_call(&init_once, slow_init);
   ASSERT(init_runs == 1, "later calls don't run it again");
   PASS(test_name);
}

/* ================================================================== */
/* cond                                                               */
/* ================================================================== */

typedef struct {
   mutex m;
   cond c;
   int ready;
   int woken;
} gate;

static void wait_gate(void *arg) {
   gate *g = arg;
   mutex_lock(&g->m);
   while (!g->ready)
      cond_wait(&g->c, &g->m);
   g->woken++;
   mutex_unlock(&g->m);
}

void test_cond_broadcast(void) {
   const char *test_name = "cond_broadcast";
   gate g = {0};
   mutex_init(&g.m);
   cond_init(&g.c);

   thread t[NTHREADS];
   for (int i = 0; i < NTHREADS; i++)
      thread_create(&t[i], wait_gate, &g);
   thread_sleep_ms(20); /* let them block (not required for correctness) */

   mutex_lock(&g.m);
   g.ready = 1;
   mutex_unlock(&g.m);
   cond_broadcast(&g.c);

   for (int i = 0; i < NTHREADS; i++)
      thread_join(&t[i]);
   ASSERT(g.woken == NTHREADS, "woken = %d", g.woken);

   cond_destroy(&g.c);
   mutex_destroy(&g.m);
   PASS(test_name);
}

void test_cond_wait_ms_timeout(void) {
   const char *test_name = "cond_wait_ms timeout";
   mutex m;
   cond c;
   mutex_init(&m);
   cond_init(&c);

   mutex_lock(&m);
   uint64_t t0 = now_ms();
   /* loop away spurious wakeups until the wait actually times out */
   while (cond_wait_ms(&c, &m, 50))
      ;
   uint64_t dt = now_ms() - t0;
   mutex_unlock(&m);
   ASSERT(dt >= 45, "waited %llu ms", (unsigned long long)dt);

   cond_destroy(&c);
   mutex_destroy(&m);
   PASS(test_name);
}

/* ================================================================== */
/* sema                                                               */
/* ================================================================== */

void test_sema_count(void) {
   const char *test_name = "sema count";
   sema s;
   sema_init(&s, 2);

   ASSERT(sema_trywait(&s), "1st of 2");
   ASSERT(sema_trywait(&s), "2nd of 2");
   ASSERT(!sema_trywait(&s), "count is 0");

   sema_post(&s); /* nobody waiting: remembered, not lost */
   ASSERT(sema_trywait(&s), "post is remembered");
   ASSERT(!sema_trywait(&s), "and used once");

   sema_post_n(&s, 3);
   sema_post_n(&s, 0);
   ASSERT(sema_drain(&s) == 3, "post_n adds n; post_n(0) adds nothing");

   /* destroying with the count below its initial value is fine (libdispatch
    * would abort if sema_init created it at the initial value) */
   sema_destroy(&s);
   sema_init(&s, 5);
   sema_wait(&s);
   sema_destroy(&s);
   PASS(test_name);
}

void test_sema_wait_ms(void) {
   const char *test_name = "sema_wait_ms";
   sema s;
   sema_init(&s, 1);

   ASSERT(sema_wait_ms(&s, 1000), "available: returns at once");

   uint64_t t0 = now_ms();
   ASSERT(!sema_wait_ms(&s, 50), "empty: times out");
   uint64_t dt = now_ms() - t0;
   ASSERT(dt >= 45 && dt < 1000, "waited %llu ms", (unsigned long long)dt);

   ASSERT(!sema_wait_ms(&s, 0), "0 ms on empty: fails at once");

   sema_destroy(&s);
   PASS(test_name);
}

/* Producer/consumer: a bounded ring guarded by two semaphores (free slots,
 * filled slots) and a mutex. Every produced value must arrive exactly once. */
#define RING  4
#define ITEMS 20000
#define NPROD 4

typedef struct {
   sema free_slots, filled;
   mutex m;
   int ring[RING];
   int head, tail;
   int next_item; /* producers' shared counter */
   long sum;      /* consumer's total */
} pipeline;

static void produce(void *arg) {
   pipeline *p = arg;
   for (;;) {
      mutex_lock(&p->m);
      int item = p->next_item < ITEMS ? ++p->next_item : 0;
      mutex_unlock(&p->m);
      if (!item)
         return;

      sema_wait(&p->free_slots);
      mutex_lock(&p->m);
      p->ring[p->tail] = item;
      p->tail = (p->tail + 1) % RING;
      mutex_unlock(&p->m);
      sema_post(&p->filled);
   }
}

static void consume(void *arg) {
   pipeline *p = arg;
   for (int i = 0; i < ITEMS; i++) {
      sema_wait(&p->filled);
      mutex_lock(&p->m);
      int item = p->ring[p->head];
      p->head = (p->head + 1) % RING;
      mutex_unlock(&p->m);
      sema_post(&p->free_slots);
      p->sum += item;
   }
}

void test_sema_pipeline(void) {
   const char *test_name = "sema producer/consumer";
   pipeline p = {0};
   sema_init(&p.free_slots, RING);
   sema_init(&p.filled, 0);
   mutex_init(&p.m);

   thread prod[NPROD], cons;
   thread_create(&cons, consume, &p);
   for (int i = 0; i < NPROD; i++)
      thread_create(&prod[i], produce, &p);
   for (int i = 0; i < NPROD; i++)
      thread_join(&prod[i]);
   thread_join(&cons);

   long want = (long)ITEMS * (ITEMS + 1) / 2;
   ASSERT(p.sum == want, "sum = %ld, want %ld", p.sum, want);
   uint32_t free_n = sema_drain(&p.free_slots), filled_n = sema_drain(&p.filled);
   ASSERT(free_n == RING && filled_n == 0, "ring drained: free %u, filled %u",
          free_n, filled_n);

   mutex_destroy(&p.m);
   sema_destroy(&p.filled);
   sema_destroy(&p.free_slots);
   PASS(test_name);
}

/* sema_init(&s, n) as a concurrency limit: never more than n inside. */
#define LIMIT 3

typedef struct {
   sema slots;
   mutex m;
   int inside, max_inside;
} limiter;

static void enter_limited(void *arg) {
   limiter *l = arg;
   for (int i = 0; i < 200; i++) {
      sema_wait(&l->slots);
      mutex_scope(&l->m) {
         if (++l->inside > l->max_inside)
            l->max_inside = l->inside;
      }
      mutex_scope(&l->m) { l->inside--; }
      sema_post(&l->slots);
   }
}

void test_sema_limit(void) {
   const char *test_name = "sema concurrency limit";
   limiter l = {0};
   sema_init(&l.slots, LIMIT);
   mutex_init(&l.m);

   run_threads(NTHREADS, enter_limited, &l);
   ASSERT(l.max_inside >= 1 && l.max_inside <= LIMIT, "max inside = %d",
          l.max_inside);
   ASSERT(sema_drain(&l.slots) == LIMIT, "all slots returned");

   mutex_destroy(&l.m);
   sema_destroy(&l.slots);
   PASS(test_name);
}

/* ================================================================== */
/* waitgroup                                                          */
/* ================================================================== */

typedef struct {
   waitgroup wg;
   mutex m;
   int finished;
} crew;

static void crew_work(void *arg) {
   crew *c = arg;
   thread_sleep_ms(10);
   mutex_scope(&c->m) { c->finished++; }
   waitgroup_done(&c->wg);
}

void test_waitgroup(void) {
   const char *test_name = "waitgroup";
   crew c = {.finished = 0};
   waitgroup_init(&c.wg);
   mutex_init(&c.m);

   waitgroup_wait(&c.wg); /* nothing added: returns at once */

   for (int round = 0; round < 2; round++) { /* reusable after a wait */
      thread t[NTHREADS];
      for (int i = 0; i < NTHREADS; i++) {
         waitgroup_add(&c.wg, 1);
         thread_create(&t[i], crew_work, &c);
         thread_detach(&t[i]); /* the group, not join, says when they end */
      }
      waitgroup_wait(&c.wg);
      int finished = 0;
      mutex_scope(&c.m) { finished = c.finished; }
      ASSERT(finished == NTHREADS * (round + 1), "round %d: %d finished",
             round, finished);
   }

   /* crew_work's last step is waitgroup_done, and the threads were
    * detached, so give them a moment to leave before c goes away. */
   thread_sleep_ms(20);
   mutex_destroy(&c.m);
   waitgroup_destroy(&c.wg);
   PASS(test_name);
}

void test_waitgroup_wait_ms(void) {
   const char *test_name = "waitgroup_wait_ms";
   waitgroup wg;
   waitgroup_init(&wg);

   ASSERT(waitgroup_wait_ms(&wg, 0), "empty group: true at once");

   waitgroup_add(&wg, 2);
   uint64_t t0 = now_ms();
   ASSERT(!waitgroup_wait_ms(&wg, 50), "pending: times out");
   uint64_t dt = now_ms() - t0;
   ASSERT(dt >= 45 && dt < 1000, "waited %llu ms", (unsigned long long)dt);

   waitgroup_done(&wg);
   ASSERT(!waitgroup_wait_ms(&wg, 0), "one still pending");
   waitgroup_done(&wg);
   ASSERT(waitgroup_wait_ms(&wg, 0), "all done");

   waitgroup_destroy(&wg);
   PASS(test_name);
}

int main(void) {
   setvbuf(stdout, NULL, _IONBF, 0); /* see progress even if a test hangs */
   printf(COLOR_BOLD "\nsync tests\n" COLOR_RESET "\n");
   test_thread_join();
   test_thread_detach();
   test_thread_time();
   test_mutex_excludes();
   test_mutex_static_init();
   test_mutex_trylock();
   test_mutex_scope();
   test_rwlock_modes();
   test_rwlock_consistency();
   test_once();
   test_cond_broadcast();
   test_cond_wait_ms_timeout();
   test_sema_count();
   test_sema_wait_ms();
   test_sema_pipeline();
   test_sema_limit();
   test_waitgroup();
   test_waitgroup_wait_ms();

   if (_failed == 0)
      printf("\n" COLOR_BOLD COLOR_GREEN "All tests passed." COLOR_RESET
             "\n\n");
   else
      printf("\n" COLOR_BOLD COLOR_RED "%d test(s) failed." COLOR_RESET "\n\n",
             _failed);
   return _failed != 0;
}
