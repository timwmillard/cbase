#define WEBC_MAILBOX_IMPLEMENTATION
#include "webc_mailbox.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"

#define PRODUCERS 4
#define PER_PRODUCER 20000

static mailbox mb;
static int wakes; // only touched under wake_lock
static pthread_mutex_t wake_lock = PTHREAD_MUTEX_INITIALIZER;

static void on_wake(void *ud) {
   CHECK(ud == &mb);
   pthread_mutex_lock(&wake_lock);
   wakes++;
   pthread_mutex_unlock(&wake_lock);
}

static void *producer(void *arg) {
   int p = (int)(intptr_t)arg;
   char buf[32];
   for (int i = 0; i < PER_PRODUCER; i++) {
      int n = snprintf(buf, sizeof(buf), "%d", i);
      while (!mailbox_push(&mb, p, (uint64_t)i, buf, (size_t)n))
         ;
   }
   return NULL;
}

static void test_basic(void) {
   mailbox m;
   mailbox_init(&m, NULL);
   mailbox_msg msg;
   CHECK(!mailbox_pop(&m, &msg));
   CHECK(mailbox_push(&m, 1, 7, "hello", 5));
   CHECK(mailbox_push(&m, 2, 8, NULL, 0));
   CHECK(mailbox_pop(&m, &msg));
   CHECK(msg.type == 1 && msg.id == 7 && msg.len == 5 &&
         strcmp(msg.data, "hello") == 0);
   CHECK(mailbox_pop(&m, &msg));
   CHECK(msg.type == 2 && msg.id == 8 && msg.len == 0 && msg.data &&
         msg.data[0] == '\0');
   CHECK(!mailbox_pop(&m, &msg));
   // Freed with messages still queued (and one popped).
   CHECK(mailbox_push(&m, 3, 0, "x", 1));
   CHECK(mailbox_push(&m, 4, 0, "y", 1));
   CHECK(mailbox_pop(&m, &msg));
   mailbox_free(&m);
}

static void test_threads(void) {
   mailbox_init(&mb, &(mailbox_desc){.wake = on_wake, .user_data = &mb});
   pthread_t t[PRODUCERS];
   for (int p = 0; p < PRODUCERS; p++)
      pthread_create(&t[p], NULL, producer, (void *)(intptr_t)p);

   int next[PRODUCERS] = {0}; // per producer, messages arrive in order
   int total = 0;
   while (total < PRODUCERS * PER_PRODUCER) {
      mailbox_msg m;
      while (mailbox_pop(&mb, &m)) {
         CHECK(m.type >= 0 && m.type < PRODUCERS);
         CHECK(m.id == (uint64_t)next[m.type]);
         CHECK(atoi(m.data) == next[m.type]);
         next[m.type]++;
         total++;
      }
   }
   for (int p = 0; p < PRODUCERS; p++)
      pthread_join(t[p], NULL);
   mailbox_msg m;
   CHECK(!mailbox_pop(&mb, &m));
   CHECK(wakes >= 1);
   mailbox_free(&mb);
}

int main(void) {
   test_basic();
   test_threads();
   return test_report("mailbox_test");
}
