// tracker — drives a real base.h arena and records what each call returned,
// so the UI can draw the arena's regions and the blocks inside them.
//
// Nothing here simulates the arena: region sizes, lengths and the end pointer
// are read from the arena's own headers after every call. The tracker only
// remembers which pointers were handed out, by which call, and drops the ones
// a reset or temp scope has reclaimed (their offset is past the region's len).
#ifndef TRACKER_H
#define TRACKER_H

#include "base.h"

typedef enum {
   KIND_ALLOC,
   KIND_CALLOC,
   KIND_REALLOC,
   KIND_LIST,
   KIND_TEXT,
   KIND_COUNT
} block_kind;

typedef struct {
   u64 id;
   const u8 *ptr;
   usize bytes; // what the caller asked for
   usize words; // what the arena took: bytes rounded up to sizeof(uptr)
   block_kind kind;
   bool stale;  // copied away by arena_realloc; the bytes stay until a reset
   string call; // the C that returned this pointer
} block;

LIST(block, block_list)
LIST(u64, u64_list)

// One arena_region, as read from its header.
typedef struct {
   const void *addr; // the malloc'd block, header first
   const u8 *data;
   usize cap; // words of data
   usize len; // words handed out
} region_info;

#define TRACKER_MAX_REGIONS 64
#define TRACKER_MAX_TEMPS   16

typedef struct {
   arena a;     // the arena under the microscope
   arena book;  // the tracker's own memory: blocks, call text, log
   u64_list xs; // a LIST that grows in `a`
   block_list blocks;
   string_list log; // newest last
   arena_temp temps[TRACKER_MAX_TEMPS];
   int ntemps;
   u64 next_id;
   int mallocs, frees;
   int frame; // counter for arena_sprintf
   u64 last;  // id of the block the last call returned, 0 if none
} tracker;

void tracker_init(tracker *t);
void tracker_free(tracker *t);
// Release the arena and forget everything, as if freshly initialised.
void tracker_clear(tracker *t);

// Each call runs the named base.h function on t->a and appends to t->log.
void tracker_alloc(tracker *t, usize bytes);
void tracker_calloc(tracker *t, usize bytes);
void tracker_sprintf(tracker *t);
// arena_realloc to twice the size: block `id` if it is live and not the
// list's storage, else the newest such block.
void tracker_grow(tracker *t, u64 id);
void tracker_push(tracker *t, int n);
void tracker_temp_begin(tracker *t);
void tracker_temp_end(tracker *t);
void tracker_reset(tracker *t);
void tracker_release(tracker *t);

// Reading the arena.
int tracker_regions(const tracker *t, region_info *out, int max);
int tracker_end_region(const tracker *t); // -1 when the arena is empty
// Where a block lives; false if no region holds it.
bool tracker_place(const tracker *t, const u8 *p, int *region, usize *off);
// A temp mark's region and length; false if the mark is on an empty arena.
bool tracker_mark(const tracker *t, int i, int *region, usize *len);
block *tracker_find(tracker *t, u64 id);

typedef struct {
   usize regions;
   usize reserved; // malloc'd, headers included
   usize used;     // behind the bump pointers
   usize live;     // asked for by live blocks
   usize padding;  // word rounding in live blocks
   usize stale;    // old copies left by arena_realloc
   usize stranded; // free tails of regions before end, never revisited
   usize free;     // room at and after end
} tracker_stats;

tracker_stats tracker_stats_of(const tracker *t);

#define ARENA_WORD sizeof(uptr)

#endif
