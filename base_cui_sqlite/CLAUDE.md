# CLAUDE.md

## Project

base_cui_sqlite is a starter for native desktop apps built with
[CUI](https://github.com/yappologistic/CUI), an immediate-mode C UI library,
backed by a SQLite database, together with `base.h` from cbase.

- Target: `app` (`src/main.c`; `app.app` on macOS). Optional argument: the
  database path; the default is `app.db` in the per-user data folder
  (`default_db_path` in `src/main.c`).
- Platforms: macOS (Metal renderer via `CUI_METAL`), Linux, Windows

```sh
make        # cmake -B build && cmake --build build
make run    # build and run ./build/app (or build/app.app)
make macos | windows | linux   # packaged releases (see README.md)
```

## Generating UI: read the CUI docs first

CUI's full documentation is vendored at `deps/CUI/docs/`. Before writing or
changing any UI code, read the docs that cover what you're building. Don't
guess at component names, options or return values: CUI has a large API and
its conventions are specific. Start from `deps/CUI/docs/README.md`, which
indexes everything.

Which doc to read for what:

| Task | Read |
|---|---|
| App loop, immediate mode, named arguments, containers | `getting-started.md` |
| A small app end to end | `tutorial.md` |
| Window, when frames happen, threads, what components return | `apps.md` |
| Complete programs: form, sorted table, list + detail, background task, clock, saved settings | `recipes.md` |
| Rows, columns, sizes, alignment, grids, scrolling, split views | `layout.md` |
| Finding a component and its options | `components.md`, then `components-more.md` |
| Colours, light/dark, accents, fonts, motion | `theming.md` |
| Icons | `icons.md` (names in `include/cui/cui_icons.h`) |
| Drawing your own component (canvas, state, animation) | `custom-components.md` |
| Visual and interaction rules | `design.md` |

The API is documented inline in `deps/CUI/include/cui/cui.h`,
`cui_app.h` and `cui_render.h`. When a doc and the header disagree, the
header is the source of truth for the vendored version (v1.5.0, pinned in
`deps.lua`). `cui.h` is large: grep it for the function you need rather
than reading it whole.

Before building a screen, check `recipes.md` for a program that already does
something close, and `components.md` / `components-more.md` for an existing
component, before composing one by hand or writing a canvas component.

Key things to get right (details in the docs above):

- **Immediate mode.** UI is declared every frame inside the loop in
  `src/main.c`. Application state lives in your own variables; components
  read and write them through pointers (`bool *`, `float *`, text buffers).
- **Return values.** A component returns what happened this frame: `bool`
  (clicked / changed), an `int` index (-1 for none), `int` flags tested with
  `&`, or a result struct for the larger components.
- **Identity.** A component's label is its identity within a scope. Two
  with the same label need a key (`"Delete##row"`) or an id scope
  (`cui_push_id_int(ui, i)` ... `cui_pop_id(ui)`), e.g. per list row.
- **Always-call components.** Popovers, tooltips, sheets and dialogs are
  called every frame, not inside the `if` that opens them; the library or
  your `bool` holds whether they're open.
- **Frames are event driven.** Nothing redraws on a clock. For time-based
  UI call `cui_request_wakeup(ui, secs)` every frame you need it. Never do
  slow work (file I/O, network) in the frame; use another thread that never
  calls CUI, and share plain data with it.
- **Design rules.** Follow `design.md`, especially "What generic looks
  like": no gradients or glows, no cards inside cards, left aligned, verb +
  object button labels, specific plausible example content, keyboard
  support for every action, tooltips on icon-only buttons.

## Database: SQL in sql/, generated C in src/

- `sql/schema.sql`: the schema. Embedded by `embedc` into `src/schema.h`
  (`schema_data`) and run on every startup, so use `create table if not
  exists`. There are no migrations: plan for them before shipping a schema
  change to users.
- `sql/queries.sql`: named queries (`-- name: GetPeople :many`, `:one`,
  `:exec`). `sql2c` (configured by `sql/config.txt`) turns them into typed
  functions and structs in `src/queries.h`; read the generated header for
  exact signatures. Its implementation is compiled in `src/deps.c`
  (`#define QUERIES_IMPLEMENTATION`).
- Generated functions take a `sql_allocator`; adapt an `arena` with
  `arena_alloc_fn` as `src/main.c` does. Results live in that arena.
- Never edit `src/queries.h` or `src/schema.h` by hand. A native build
  regenerates them when `sql/` changes; commit them, because a cross build
  (`make windows`) can't run the tools and uses the committed copies.
- Queries run on the UI thread here because they're small and local. Move
  anything slow to another thread (see "Frames are event driven" above).

## Testing UI headlessly

CUI runs without a window. A test creates its own context, feeds it input,
and calls the same frame function the app uses. It then checks the app's
state, or renders the frame to a PNG with CUI's software rasterizer
(`cui_sw_*` and `cui_write_png` in `cui_render.h`). That needs no GPU and
no display, so it works in ctest and on CI.

**Make the app reachable.** The UI is already `static void frame(cui_ctx
*ui, void *user)` over `app_state`. Guard `main` with
`#ifndef APP_NO_MAIN`, and have the test `#define APP_NO_MAIN` and then
`#include "main.c"`, so it sees the `static` frame, state and helpers
without exporting them. Open the database with `open_db(&s, ":memory:")`:
each test gets a fresh schema and never touches the user's file.

```c
#define APP_NO_MAIN
#include "main.c"
#include <cui/cui_render.h>
#include <stdlib.h>

static void run(cui_ctx *ui, app_state *s, int frames) {
   for (int i = 0; i < frames; i++) {
      cui_begin_frame(ui, 1.0f / 60);
      frame(ui, s);
      cui_end_frame(ui);
   }
}

// A click takes three frames: move, press, release.
static void click(cui_ctx *ui, app_state *s, cui_rect r) {
   cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2);
   run(ui, s, 1);
   cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
   run(ui, s, 1);
   cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
   run(ui, s, 1);
}

int main(void) {
   app_state s = {0}; // or however main sets it up
   cui_sw_renderer *sw = cui_sw_create();
   cui_ctx *ui = cui_create(&(cui_ctx_desc){.renderer = cui_sw_iface(sw),
                                            .theme = CUI_THEME_DARK});
   cui_set_viewport(ui, 560, 520, 2); // points, and pixels per point
   run(ui, &s, 2);                    // positions come from the last layout

   click(ui, &s, cui_get_rect(ui, cui_make_id(ui, "Add person")));
   bool ok = /* check s */ true;

   run(ui, &s, 60); // let animations finish before taking a picture
   int w = 560 * 2, h = 520 * 2;
   unsigned char *px = malloc((size_t)w * h * 4);
   cui_sw_render(sw, cui_get_draw_data(ui), px, w, h, w * 4, CUI_SW_RGBA);
   cui_write_png("build/test.png", px, w, h, w * 4);
   free(px);
   cui_destroy(ui);
   cui_sw_destroy(sw);
   return ok ? 0 : 1;
}
```

Things that catch tests out:

- **Finding a component.** `cui_get_rect(ui, cui_make_id(ui, "Label"))`
  finds a button, but not every component's id is its label (a switch's
  isn't). The reliable way: record `cui_last_rect(ui)` right after the
  component in `frame`, into a field of the state that only tests read.
  Rects come from the previous frame, so run a frame or two first.
- **Off-screen components.** A component scrolled out of view, or outside
  the viewport, can't be clicked. Scroll with `cui_input_scroll`, or use a
  taller viewport.
- **Typing.** Click the field, then call `cui_input_text(ui, "Ines")`. Send
  Enter, Backspace, Escape and shortcuts with
  `cui_input_key(ui, key, down, mods)`, as a down frame and then an up
  frame. `CUI_MOD_PRIMARY` is Cmd on macOS and Ctrl elsewhere.
- **Focus and frame state.** Calls such as `cui_wants_keyboard` describe
  the frame being built, so call them inside `frame` (between
  `cui_begin_frame` and `cui_end_frame`), not after it.
- **Shared ids.** If a click does nothing, or acts on the wrong component,
  check for two components with the same label in one scope (a scroll
  area and a list, a canvas and an input). They share one state slot.
- **Fixed results.** Set the theme in `cui_ctx_desc`: a test context does
  not follow the system theme. Always pass `dt = 1.0f / 60`, so animations
  advance the same way on every run.

Build each test as a plain console executable (no `cui_app_target`) and
register it with ctest:

```cmake
enable_testing()
add_executable(app_test src/app_test.c src/deps.c deps/sqlite3.c)
target_include_directories(app_test PRIVATE src deps)
target_link_libraries(app_test PRIVATE cui::cui)
if(NOT CMAKE_CROSSCOMPILING)
    add_dependencies(app_test generate_queries generate_schema)
endif()
add_test(NAME app_test COMMAND app_test)
```

Run them with `ctest --test-dir build --output-on-failure`.

For a quick look at the real window instead, `CUI_SCREENSHOT=out.png
CUI_SCREENSHOT_FRAMES=60 ./build/app` saves a frame and quits. It opens a
window, so it is not for CI.

## Core rule: a C compiler and CMake are the only build requirements

A fresh clone must build with nothing installed except a C11 compiler and
CMake (>= 3.15):

```sh
cmake -B build
cmake --build build
```

Everything else the build needs is either CMake itself or source that lives in
this repo and is compiled by this build. Concretely:

- **No** system packages: no `find_package`, `pkg-config`, Homebrew/apt
  libraries, or "install X first" steps. The only exceptions are the OS SDK
  itself (libc, `m`, `pthread`, platform frameworks such as Cocoa/Metal on
  macOS, `user32`/`gdi32` on Windows).
- **No** network at build time: no `FetchContent`, `ExternalProject`,
  `git submodule`, or downloads in CMake.
- **No** scripting languages in the build: no Python, Perl, Node, Lua, Bash,
  or `sed`/`awk` steps. If CMake can do it (`file()`, `string()`,
  `configure_file()`, `cmake -P`), use CMake. Otherwise write a small C tool
  and vendor it.
- The `Makefile` is only a convenience wrapper around the two commands
  above. Never put build logic in it that CMake doesn't also have.

If a change seems to need a new external requirement, stop and ask instead of
adding it.

## Dependencies: vendored with cdeps

All third-party code is vendored into the repo with `cdeps` and committed.

- `deps.lua` — the spec: which repos, at which tag/branch, which files.
- `deps.lock` — generated by cdeps; pins commits and hashes. Never edit by
  hand.
- `deps/` — the vendored source. Committed. Never edit files here directly;
  fix upstream and re-vendor, or vendor a fork.

Current deps:

- `deps/base.h` — from cbase. Its implementation is in `src/deps.c`
  (`#define BASE_IMPLEMENTATION`).
- `deps/sqlite3.c`, `deps/sqlite3.h` — the SQLite amalgamation, compiled
  into the app (and into `sql2c`).
- `tool/sql2c/`, `tool/embedc/` — cbase's code generators (cdeps entry
  `cbase-tool`), built by this build and run to generate `src/queries.h`
  and `src/schema.h`.
- `deps/CUI/` — CUI v1.5.0, including its `docs/`. Built with
  `add_subdirectory(deps/CUI)` and linked as `cui::cui`;
  `cui_app_target(app)` sets up the executable. CUI options are set with
  `set(... CACHE BOOL "" FORCE)` before the `add_subdirectory`.

cdeps is a maintainer tool, not a build requirement: it is only needed to
add or update deps. Because `deps/` is committed, building never runs it.

```sh
cdeps add <user/repo>   # add a dependency (then trim files/subdir in deps.lua)
cdeps update [name]     # bump to the ref in deps.lua, rewrite lock
cdeps verify            # check deps/ matches the lock (run before committing)
cdeps remove <name>
cdeps docs
```

Rules for choosing and using deps:

- Keep the set minimal. Prefer writing a small amount of code over adding a
  dependency. Ask before adding one. CUI already covers most UI needs.
- Prefer single-header / few-file C libraries. Vendor only the files needed
  (`files = { ... }`, `flatten = true`) rather than whole repos.
- Pin to a tag or commit, never a moving branch for release code.
- When bumping CUI, keep `docs/**` in its `files` list so the docs match
  the vendored code.

## Layout

```
CMakeLists.txt   the build
Makefile         convenience wrapper
deps.lua         cdeps spec
deps.lock        cdeps lock (generated)
deps/base.h      cbase base library
deps/CUI/        CUI library, headers and docs (docs/ is the UI reference)
deps/sqlite3.*   SQLite amalgamation
sql/             schema.sql, queries.sql, sql2c config.txt
tool/            sql2c and embedc code generators (vendored from cbase)
src/main.c       the app: window, frame loop and database
src/deps.c       implementations of single-header deps and queries.h
src/queries.h    generated by sql2c (committed)
src/schema.h     generated by embedc (committed)
release/         macOS Info.plist and Linux .desktop templates for packaged builds
.github/workflows/release.yml   builds all three platforms on a v* tag
```

## Writing C

- C11 (`set(CMAKE_C_STANDARD 11)`). Must compile cleanly with
  `-Wall -Wextra -Wpedantic` on Clang and GCC; treat new warnings as errors.
- Format with the repo's `.clang-format` (LLVM base, 3-space indent, 80
  columns, `int *p`). Run `clang-format -i` on files you touch.
- Use `base.h` rather than reinventing basics:
  - Fixed-size types: `u8`..`u64`, `i8`..`i64`, `usize`, `isize`, `f32`,
    `f64`.
  - Memory: allocate from an `arena`, not ad-hoc `malloc`/`free`. Use
    `arena_temp_begin`/`arena_temp_end` for scratch work. Lifetimes are
    tied to arenas, so functions that allocate take an `arena *`.
  - Strings: `string` (pointer + length) slices with `S("lit")` and
    `STR_ARG(s)` for `%.*s`; build with `string_builder`. Only convert to
    null-terminated (`string_cstr`) at API boundaries that need it, which
    includes most CUI calls taking labels.
  - `ARRAY_SIZE`, `UNREACHABLE()`, `PRINTF_LIKE` for format-checked
    varargs, `LIST(T, name)` for dynamic arrays.
- Naming: `snake_case` for functions, variables, and types;
  `UPPER_CASE` for macros and constants. Prefix public functions with the
  module name (`string_trim`, `sb_append`).
- Mark everything not used outside its file `static`. Keep headers small.
- Prefer plain structs, functions, and data over abstraction layers. No
  hidden global state unless it's genuinely process-wide.
- Handle errors at the point they occur: return a status / zero value and
  let the caller decide. `assert` for programmer errors, not for input
  validation.
- Comments explain why, not what. Match the comment density of the
  surrounding code.
- Avoid compiler-specific extensions unless gated behind a macro with a
  portable fallback (see how `base.h` handles `UNREACHABLE`).

## Before finishing a change

1. `cmake -B build && cmake --build build` succeeds from a clean `build/`
   with no new warnings.
2. The app runs (`make run`) and the changed screen behaves as intended.
   If there are headless tests, `ctest --test-dir build` passes.
3. If deps changed: `cdeps verify` passes and `deps.lua`, `deps.lock`, and
   `deps/` are committed together.
4. No new system, network, or scripting-language requirement was introduced.
