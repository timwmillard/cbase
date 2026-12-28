// ops — runs one base.h string function on a source string and describes
// what came back, for stringvis to draw.
//
// A `string` is only { data, len }, so the interesting question about every
// result is where its bytes live. ops does not answer it: it reports the
// string structs the call produced, exactly as returned, and every block it
// allocated. The caller finds out where each one points by comparing
// pointers.
#ifndef OPS_H
#define OPS_H

#include "base.h"

typedef enum {
   // Slices: no allocation, results point into s.
   OP_SLICE,
   OP_PREFIX,
   OP_SUFFIX,
   OP_TRIM,
   OP_TRIM_LEFT,
   OP_TRIM_RIGHT,
   OP_TRIM_PREFIX,
   OP_TRIM_SUFFIX,
   // Search and compare.
   OP_INDEX_OF,
   OP_LAST_INDEX_OF,
   OP_INDEX_OF_CHAR,
   OP_INDEX_OF_ANY,
   OP_CONTAINS,
   OP_STARTS_WITH,
   OP_ENDS_WITH,
   OP_EQ_NOCASE,
   OP_CMP,
   // Splitting.
   OP_CUT,
   OP_EACH_SPLIT,
   OP_SPLIT,
   // Transforms: new bytes in the arena.
   OP_UPPER,
   OP_LOWER,
   OP_CONCAT,
   OP_REPLACE,
   OP_DUP,
   OP_CSTR,
   // Parsing.
   OP_TO_I64,
   OP_TO_U64,
   OP_TO_F64,
   // UTF-8.
   OP_RUNES,
   OP_UTF8_PREFIX,
   // string_builder.
   OP_BUILDER,
   OP_COUNT
} op_kind;

typedef enum {
   GROUP_SLICE,
   GROUP_SEARCH,
   GROUP_SPLIT,
   GROUP_TRANSFORM,
   GROUP_PARSE,
   GROUP_UTF8,
   GROUP_BUILD,
   GROUP_COUNT
} op_group;

// What an op is called and which arguments it takes. A NULL label means the
// op does not use that argument.
typedef struct {
   const char *name;
   op_group group;
   const char *text_label;  // first string argument
   const char *text2_label; // second string argument
   const char *n_label;     // first integer argument
   const char *n2_label;    // second integer argument
   const char *text_default;
   const char *text2_default;
   isize n_default, n2_default;
   bool n_signed; // n may be negative (string_slice counts from the end)
   const char *returns; // the C return type, as shown
   bool chain;          // returns one string, so another step can follow
} op_info;

extern const op_info OP_INFO[OP_COUNT];
extern const char *const GROUP_NAME[GROUP_COUNT];

typedef struct {
   string s;     // the source
   string text;  // needle, separator, prefix, ...
   string text2; // replacement
   isize n, n2;
   // What the call text names the input and the returned string: "s" and
   // "r1", then "r1" and "r2" down a chain. Empty means "s" and "result".
   string in_name, out_name;
} op_args;

// A position in the source that is not a string of its own, such as a match
// or the first difference: bytes [off, off + len) of s.
typedef struct {
   usize off, len;
   string label;
} span;

// A string struct the call produced, as it was returned.
typedef struct {
   string label;
   string str;
} named;

// A block the call allocated in the data arena: a copy, a builder buffer or
// an array of `string` structs. `extra` bytes after len are part of the
// block too (the NUL that copies carry, or a builder's spare capacity).
typedef struct {
   const u8 *data;
   usize len, extra;
   string label;
   bool stale;   // left behind by a builder that grew
   bool structs; // the bytes are string structs, not text
} buffer;

typedef struct {
   usize pos, size;
   rune r;
} rune_cell;

LIST(span, span_list)
LIST(named, named_list)
LIST(buffer, buffer_list)
LIST(rune_cell, rune_list)

typedef struct {
   string call;       // the C, as you would write it
   string value;      // what it returned
   string note;       // why it looks the way it does
   bool failed;       // the call reported failure (not found, parse error, ...)
   string out;        // the returned string, when OP_INFO[op].chain
   named_list values; // every string struct the call returned
   span_list spans;   // marks in s
   buffer_list buffers; // allocations in the data arena, in order
   rune_list runes;
} op_result;

// Runs `op`. Whatever the string function allocates goes in `data` and
// nothing else does, so `data` holds exactly the blocks in `buffers`. The
// result's own text and lists come from `a`. Both must outlive the result.
op_result op_run(arena *data, arena *a, op_kind op, op_args args);

#endif
