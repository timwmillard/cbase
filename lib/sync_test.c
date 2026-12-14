#define SYNC_IMPLEMENTATION
#include "sync.h"

#include <pthread.h> /* the test spawns threads; sync.h doesn't (yet) */
#include <stdio.h>
#include <time.h>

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
static void run_threads(int n, void *(*fn)(void *), void *arg) {
   pthread_t t[NTHREADS];
   for (int i = 0; i < n; i++)
      pthread_create(&t[i], NULL, fn, arg);
   for (int i = 0; i < n; i++)
      pthread_join(t[i], NULL);
}

/* Milliseconds on a monotonic clock; only differences mean anything. */
static uint64_t now_ms(void) {
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* The semaphore's count, found by taking it to 0 (the count isn't readable
 * otherwise). Leaves the semaphore at 0. */
static uint32_t sema_drain(sema *s) {
   uint32_t n = 0;
   while (sema_trywait(s))
      n++;
   return n;
}

static void sleep_ms(long ms) {
   struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
   nanosleep(&ts, NULL);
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

static void *count_up(void *arg) {
   counter *c = arg;
   for (int i = 0; i < ITERS; i++) {
      mutex_lock(&c->m);
      c->n++;
      mutex_unlock(&c->m);
   }
   return NULL;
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

/* Report whether another thread could take the mutex, releasing it again
 * if so: a thread must not exit holding a mutex. */
static void *try_from_other_thread(void *arg) {
   bool got = mutex_trylock(arg);
   if (got)
      mutex_unlock(arg);
   return (void *)(intptr_t)got;
}

void test_mutex_trylock(void) {
   const char *test_name = "mutex_trylock";
   mutex m;
   mutex_init(&m);

   ASSERT(mutex_trylock(&m), "free mutex is acquired");
   /* trylock on a mutex we hold is undefined for pthread, so ask from
    * another thread */
   pthread_t t;
   void *got;
   pthread_create(&t, NULL, try_from_other_thread, &m);
   pthread_join(t, &got);
   ASSERT(got == NULL, "held mutex is not acquired");
   mutex_unlock(&m);

   pthread_create(&t, NULL, try_from_other_thread, &m);
   pthread_join(t, &got);
   ASSERT(got != NULL, "released mutex is acquired");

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
/* cond                                                               */
/* ================================================================== */

typedef struct {
   mutex m;
   cond c;
   int ready;
   int woken;
} gate;

static void *wait_gate(void *arg) {
   gate *g = arg;
   mutex_lock(&g->m);
   while (!g->ready)
      cond_wait(&g->c, &g->m);
   g->woken++;
   mutex_unlock(&g->m);
   return NULL;
}

void test_cond_broadcast(void) {
   const char *test_name = "cond_broadcast";
   gate g = {0};
   mutex_init(&g.m);
   cond_init(&g.c);

   pthread_t t[NTHREADS];
   for (int i = 0; i < NTHREADS; i++)
      pthread_create(&t[i], NULL, wait_gate, &g);
   sleep_ms(20); /* let them block (not required for correctness) */

   mutex_lock(&g.m);
   g.ready = 1;
   mutex_unlock(&g.m);
   cond_broadcast(&g.c);

   for (int i = 0; i < NTHREADS; i++)
      pthread_join(t[i], NULL);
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
#define RING   4
#define ITEMS  20000
#define NPROD  4

typedef struct {
   sema free_slots, filled;
   mutex m;
   int ring[RING];
   int head, tail;
   int next_item; /* producers' shared counter */
   long sum;      /* consumer's total */
} pipeline;

static void *produce(void *arg) {
   pipeline *p = arg;
   for (;;) {
      mutex_lock(&p->m);
      int item = p->next_item < ITEMS ? ++p->next_item : 0;
      mutex_unlock(&p->m);
      if (!item)
         return NULL;

      sema_wait(&p->free_slots);
      mutex_lock(&p->m);
      p->ring[p->tail] = item;
      p->tail = (p->tail + 1) % RING;
      mutex_unlock(&p->m);
      sema_post(&p->filled);
   }
}

static void *consume(void *arg) {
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
   return NULL;
}

void test_sema_pipeline(void) {
   const char *test_name = "sema producer/consumer";
   pipeline p = {0};
   sema_init(&p.free_slots, RING);
   sema_init(&p.filled, 0);
   mutex_init(&p.m);

   pthread_t prod[NPROD], cons;
   pthread_create(&cons, NULL, consume, &p);
   for (int i = 0; i < NPROD; i++)
      pthread_create(&prod[i], NULL, produce, &p);
   for (int i = 0; i < NPROD; i++)
      pthread_join(prod[i], NULL);
   pthread_join(cons, NULL);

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

static void *enter_limited(void *arg) {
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
   return NULL;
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

int main(void) {
   setvbuf(stdout, NULL, _IONBF, 0); /* see progress even if a test hangs */
   printf(COLOR_BOLD "\nsync tests\n" COLOR_RESET "\n");
   test_mutex_excludes();
   test_mutex_trylock();
   test_mutex_scope();
   test_cond_broadcast();
   test_cond_wait_ms_timeout();
   test_sema_count();
   test_sema_wait_ms();
   test_sema_pipeline();
   test_sema_limit();

   if (_failed == 0)
      printf("\n" COLOR_BOLD COLOR_GREEN "All tests passed." COLOR_RESET
             "\n\n");
   else
      printf("\n" COLOR_BOLD COLOR_RED "%d test(s) failed." COLOR_RESET "\n\n",
             _failed);
   return _failed != 0;
}
