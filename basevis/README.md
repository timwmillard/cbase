# basevis

Native desktop apps that show what the code in `base.h` does to memory,
built with [CUI](https://github.com/yappologistic/CUI) on the `base_cui`
starter. Each app drives the real base.h functions and draws what they
returned. Nothing is simulated.

| App | Shows |
|---|---|
| `arenavis` | the arena allocator: regions, bump allocation, temp scopes |
| `stringvis` | `string`: chains of string functions, and where each result points |

```sh
make arenavis     # build and open one app (make run APP=... also works)
make stringvis
make test         # tracker_test, ops_test and a headless stringvis_shot
```

## arenavis

The app owns one real `arena` and runs base.h calls on it:
`arena_alloc`, `arena_array` (calloc), `arena_sprintf` and `arena_realloc`;
pushes into a `LIST`; `arena_temp_begin` and `arena_temp_end`;
`arena_reset` and `arena_release`. After each call it reads the arena's own
region headers (`next`, `len`, `cap`) and draws:

- **Region bars**: every region to scale, tagged `start`, `end`, oversized
  or stranded tail. Each block's colour shows which call made it. Grey
  blocks are stale copies that `arena_realloc` or list growth left behind.
  Amber ticks are temp marks.
- **Word map**: one region, header words first, then one square per 8-byte
  word.
- **Selected block**: the C call, the real pointer, the size asked for and
  the size taken, and the block's first bytes read straight from the arena.
- **Stats**: bytes malloc'd, bumped, live, padding, stale, stranded and free.
- **Guided tour** (`N`): 15 steps through rounding, spilling into a new
  region, oversized requests, temp scopes, reset and release.

`src/arenavis/tracker.c` keeps the list of pointers handed out and drops the
ones a reset or temp scope reclaims. To read region headers it repeats
base.h's `struct arena_region`, and `tracker_test` fails if that layout
drifts from base.h.

## stringvis

A `string` is `{ data, len }`: 16 bytes that say where some text is,
without owning it. stringvis builds a source string, runs a chain of string
functions on it, and draws where every result points.

- **Source**: the string at the top, made one of four ways:
  `string_view(input)`, `string_view_bytes(input, n)`,
  `string_from(&a, input)` (a copy in the arena) or `S("literal")`
  (read-only program data). The text is copied into `char input[256]`
  as typed. Tick "Read as a C string literal" to decode escapes the way
  C does (`\0` for a NUL byte, `\xNN` for any byte, `\n`, `\r`, `\t`,
  `\"`, `\\`). Examples that hold such bytes turn it on. For
  `S()` the text is what goes between the quotes: it is always decoded,
  into a buffer of its own that stands in for the program's read-only
  data.
  `string_view` and `string_from` stop at the first NUL, while `S()`
  counts it (len is `sizeof - 1`). `string_view_bytes` takes any n
  up to 128, so it reads straight past the terminator. The buffer starts
  out holding an earlier request with a cookie, and only the front gets
  overwritten, so reading past the end shows what a real over-read would.
- **Chain**: clicking a function on the left adds it as a step. Each step
  is a card with the function's arguments, the C call, what it returned and
  why. Its input is the string the step before returned: `s`, then `r1`,
  `r2` and so on, up to 6 steps. Only a function that returns a `string`
  can be followed. One that returns anything else (`isize`, `bool`, a
  `string_array`, a loop of tokens) ends the chain, and the list is
  disabled until it is removed. Remove a step with its ×, or the last one
  with Cmd+Backspace (Ctrl+Backspace elsewhere).
- **Memory map**: always shown, below a divider you can drag. Every string
  struct is a card with its real `.data` and `.len`, and an arrow from
  `.data` to the byte it points at. The bytes are grouped by where they
  live: the app's `char input[256]`, a literal, an argument buffer, or the
  arena. The arena is drawn block by block in allocation order, with
  alignment padding, NUL terminators and spare capacity, so a chain such
  as trim → upper → slice shows a view, a copy, then a view of the copy.
- **After arena_reset**: marks every string that points into the arena as
  dangling. That includes plain views of an arena copy.

Hover a card to highlight its bytes, or hover a byte to find the strings
that cover it. For `string_split` the array of structs is shown as raw
bytes, so its pointers can be read in little-endian. The app decides where
each string points by comparing addresses, so the picture reflects what
base.h really did.

The functions, by group:

- **Slice**: `string_slice` (negative indices), prefix, suffix and the
  trims. No copies.
- **Search**: `index_of` and friends, `contains`, `starts_with`,
  `ends_with`, `eq_nocase`, `cmp` (marks the first differing byte).
- **Split**: `string_cut`, `string_each_split` (empty tokens included), and
  `string_split`, whose one allocation is the array of `{data, len}`
  structs.
- **Transform**: upper, lower, concat, replace, dup and `string_cstr`, each
  a new buffer in the arena with its NUL just past `len`.
- **Parse**: `string_to_i64`, `_u64` and `_f64`, and why surrounding
  whitespace fails.
- **UTF-8**: `string_each_rune` groups the bytes of each codepoint and
  shows ill-formed ones as U+FFFD. Also `string_utf8_prefix`.
- **Build**: `sb_append` word by word. Each capacity doubling leaves the
  old buffer in the arena, and the app shows every one.

`src/stringvis/ops.c` runs the calls without any UI, so `ops_test` can
check what the app claims.

## Screenshots

`CUI_SCREENSHOT=out.png` saves the first frames and exits. Use it with
`ARENAVIS_TOUR=N` (open N steps into the tour). For stringvis:

- `STRINGVIS_STEPS=3,20`: start with these steps (function numbers, counted
  from 0 down the list).
- `STRINGVIS_EXAMPLE=N`: the example source, counted from 0.
- `STRINGVIS_HOME=0..3`: how `s` is made, in the order of the switch.
- `STRINGVIS_RESET=1`: turn on the arena_reset view.
- `STRINGVIS_N=N`: the `string_view_bytes` length.
- `STRINGVIS_SCROLL=N`: scroll the memory map down N points.

```sh
CUI_SCREENSHOT=out.png STRINGVIS_STEPS=3,20,0 ./build/stringvis.app/Contents/MacOS/stringvis
```

That opens a real window for a moment. `stringvis_shot` needs no window
and no GPU: it runs the app's own frame function and draws it with CUI's
software rasterizer, so it also works on a machine with no display. The
variables above still apply, and options win over them:

```sh
./build/stringvis_shot out.png --steps 3,20,0 --home 2 --light
./build/stringvis_shot out.png --example 5 --home 1 --n 60 --size 1600x1000
./build/stringvis_shot --help
```

ctest runs it once (`stringvis_shot`), so a crash while drawing fails the
tests. It writes `build/stringvis_shot_test.png`.

## Releases

```sh
make macos    # macOS universal apps: build-release/Basevis-macOS.dmg
make windows  # MinGW-w64 cross build: build-windows/Basevis-Windows.zip
make linux    # build-release/Basevis-Linux.tar.gz (needs libx11-dev)
```

Each package contains every app. Apps are declared with `basevis_app(name
title sources...)` in `CMakeLists.txt`; add new ones to `APPS` in the
`Makefile`. Add `VERSION=1.2.0` to stamp a version.
