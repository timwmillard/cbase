/* webc_mailbox.h — a mailbox: any thread pushes messages, one thread (the UI
 * thread) pops them. This is how webc's callbacks, which run on network
 * threads, reach a render loop: copy the data into the mailbox in the
 * callback and drain it once per frame. It works the same for any other
 * worker thread (file loads, database queries, image decoding).
 *
 * Toolkits with their own cross-thread queue don't need it: on Raven, post
 * with Rtask_post instead.
 *
 * Single file, stb-style. No dependencies beyond libc and the system thread
 * library. In exactly one C file:
 *
 *    #define WEBC_MAILBOX_IMPLEMENTATION
 *    #include "webc_mailbox.h"
 *
 * Usage:
 *
 *    enum { MSG_OPEN, MSG_TEXT, MSG_CLOSE };
 *    static mailbox mb;
 *    static uint64_t conn_gen; // bumped on each reconnect
 *
 *    // wake_ui: glfwPostEmptyEvent, a condition variable...
 *    mailbox_init(&mb, &(mailbox_desc){.wake = wake_ui});
 *
 *    // a websocket callback, on a network thread:
 *    static void on_message(websocket *w, const char *data, size_t len,
 *                           bool binary, void *ud) {
 *       mailbox_push(&mb, MSG_TEXT, (uint64_t)(uintptr_t)ud, data, len);
 *    }
 *
 *    // each frame, on the UI thread:
 *    mailbox_msg m;
 *    while (mailbox_pop(&mb, &m)) {
 *       if (m.id != conn_gen)
 *          continue; // from a connection that has since been freed
 *       ...
 *    }
 *
 * The id field is for that generation check: websocket_free and http_free stop
 * the callbacks, but messages already pushed stay queued.
 */

#ifndef WEBC_MAILBOX_H
#define WEBC_MAILBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
typedef struct {
   void *srw; // an SRWLOCK, without pulling in <windows.h>
} mailbox_mutex_;
#else
#include <pthread.h>
typedef pthread_mutex_t mailbox_mutex_;
#endif

typedef struct {
   // Optional. Runs on the pushing thread, outside the lock, when a message
   // lands in an empty mailbox: wake a loop that sleeps (glfwPostEmptyEvent,
   // a condition variable, ...). Wakes are edge-triggered, so drain with
   // mailbox_pop until it returns false each time.
   void (*wake)(void *user_data);
   void *user_data;
} mailbox_desc;

typedef struct {
   int type;         // as pushed: the caller's kind of message
   uint64_t id;      // as pushed: e.g. a connection generation
   const char *data; // a copy, NUL-terminated, never NULL
   size_t len;
} mailbox_msg;

typedef struct mailbox_item_ mailbox_item_;

// Public so it can live in a static or inside another struct; treat the
// fields as private.
typedef struct {
   mailbox_mutex_ lock;
   mailbox_item_ *head, *tail;
   mailbox_item_ *popped; // handed out by the last pop
   void (*wake)(void *user_data);
   void *user_data;
} mailbox;

// desc may be NULL (no wake).
void mailbox_init(mailbox *mb, const mailbox_desc *desc);
// Frees any queued messages. Stop the producers first (websocket_free /
// http_free return only once no callback is running).
void mailbox_free(mailbox *mb);

// Any thread. Queues a copy of data (may be NULL when len is 0). False when
// out of memory; the message is dropped.
bool mailbox_push(mailbox *mb, int type, uint64_t id, const void *data,
                  size_t len);

// The consumer thread only. Takes the next message, or false when empty.
// m->data stays valid until the next mailbox_pop or mailbox_free.
bool mailbox_pop(mailbox *mb, mailbox_msg *m);

#endif // WEBC_MAILBOX_H

#ifdef WEBC_MAILBOX_IMPLEMENTATION
#ifndef WEBC_MAILBOX_IMPLEMENTED
#define WEBC_MAILBOX_IMPLEMENTED

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define MAILBOX_SRW_(mb) ((PSRWLOCK) & (mb)->lock.srw)
static void mailbox_lock_init_(mailbox *mb) {
   InitializeSRWLock(MAILBOX_SRW_(mb));
}
static void mailbox_lock_destroy_(mailbox *mb) {
   (void)mb;
}
static void mailbox_lock_(mailbox *mb) {
   AcquireSRWLockExclusive(MAILBOX_SRW_(mb));
}
static void mailbox_unlock_(mailbox *mb) {
   ReleaseSRWLockExclusive(MAILBOX_SRW_(mb));
}
#else
static void mailbox_lock_init_(mailbox *mb) {
   pthread_mutex_init(&mb->lock, NULL);
}
static void mailbox_lock_destroy_(mailbox *mb) {
   pthread_mutex_destroy(&mb->lock);
}
static void mailbox_lock_(mailbox *mb) {
   pthread_mutex_lock(&mb->lock);
}
static void mailbox_unlock_(mailbox *mb) {
   pthread_mutex_unlock(&mb->lock);
}
#endif

struct mailbox_item_ {
   mailbox_item_ *next;
   int type;
   uint64_t id;
   size_t len;
   char data[]; // len bytes and a NUL
};

void mailbox_init(mailbox *mb, const mailbox_desc *desc) {
   memset(mb, 0, sizeof(*mb));
   mailbox_lock_init_(mb);
   if (desc) {
      mb->wake = desc->wake;
      mb->user_data = desc->user_data;
   }
}

void mailbox_free(mailbox *mb) {
   for (mailbox_item_ *e = mb->head; e;) {
      mailbox_item_ *next = e->next;
      free(e);
      e = next;
   }
   free(mb->popped);
   mailbox_lock_destroy_(mb);
   memset(mb, 0, sizeof(*mb));
}

bool mailbox_push(mailbox *mb, int type, uint64_t id, const void *data,
                  size_t len) {
   mailbox_item_ *e = malloc(sizeof(*e) + len + 1);
   if (!e)
      return false;
   e->next = NULL;
   e->type = type;
   e->id = id;
   e->len = len;
   if (len)
      memcpy(e->data, data, len);
   e->data[len] = '\0';

   mailbox_lock_(mb);
   bool was_empty = mb->head == NULL;
   if (mb->tail)
      mb->tail->next = e;
   else
      mb->head = e;
   mb->tail = e;
   void (*wake)(void *) = mb->wake;
   void *user_data = mb->user_data;
   mailbox_unlock_(mb);

   if (was_empty && wake)
      wake(user_data);
   return true;
}

bool mailbox_pop(mailbox *mb, mailbox_msg *m) {
   mailbox_lock_(mb);
   mailbox_item_ *e = mb->head;
   if (e) {
      mb->head = e->next;
      if (!mb->head)
         mb->tail = NULL;
   }
   mailbox_unlock_(mb);

   free(mb->popped); // only this thread touches popped
   mb->popped = e;
   if (!e)
      return false;
   *m = (mailbox_msg){e->type, e->id, e->data, e->len};
   return true;
}

#endif // WEBC_MAILBOX_IMPLEMENTED
#endif // WEBC_MAILBOX_IMPLEMENTATION
