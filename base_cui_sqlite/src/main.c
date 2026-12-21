#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(path) _mkdir(path)
#else
#include <sys/stat.h>
#define make_dir(path) mkdir(path, 0755)
#endif

#include <cui/cui.h>
#include <cui/cui_app.h>

#include "base.h"
#include "queries.h"
#include "schema.h"
#include "sqlite3.h"

// Folder name under the per-user data directory; match APP_DISPLAY_NAME.
#define APP_DIR_NAME "App"

typedef struct {
   sqlite3 *db;
   arena perm;    // lives as long as the app: the database path
   arena scratch; // the people list; reset on every reload
   PersonList people;
   bool stale; // reload people before the next frame draws them
   int selected;
   char name[64];
   double age;
   bool tried; // Add was pressed: from then on, show what is wrong
   const char *error;
} app_state;

// Adapt base.h's arena to the generated sql_allocator interface.
static void *arena_alloc_fn(void *ctx, size_t n) {
   return arena_alloc((arena *)ctx, n);
}

// Where the database lives when no path is given. A packaged app starts in
// a folder it can't write to (/ for a macOS bundle), so not the working
// directory: the per-user data directory, created if missing.
static const char *default_db_path(arena *a) {
   const char *base = NULL;
#if defined(_WIN32)
   base = getenv("APPDATA");
#elif defined(__APPLE__)
   const char *home = getenv("HOME");
   if (home)
      base = arena_sprintf(a, "%s/Library/Application Support", home);
#else
   base = getenv("XDG_DATA_HOME");
   const char *home = getenv("HOME");
   if ((!base || !*base) && home) {
      base = arena_sprintf(a, "%s/.local/share", home);
      make_dir(base);
   }
#endif
   if (!base || !*base)
      return "app.db";
   const char *dir = arena_sprintf(a, "%s/" APP_DIR_NAME, base);
   make_dir(dir); // fails harmlessly when it already exists
   return arena_sprintf(a, "%s/app.db", dir);
}

static int open_db(app_state *s, const char *path) {
   int rc = sqlite3_open(path, &s->db);
   if (rc != SQLITE_OK) {
      fprintf(stderr, "open %s: %s\n", path, sqlite3_errmsg(s->db));
      return rc;
   }

   char *errmsg = NULL;
   rc = sqlite3_exec(s->db, (const char *)schema_data, NULL, NULL, &errmsg);
   if (rc != SQLITE_OK) {
      fprintf(stderr, "schema: %s\n", errmsg);
      sqlite3_free(errmsg);
      return rc;
   }
   return SQLITE_OK;
}

static void reload_people(app_state *s) {
   arena_reset(&s->scratch);
   sql_allocator alloc = {arena_alloc_fn, &s->scratch};
   int rc;
   s->people = getPeople(alloc, s->db, &rc);
   if (rc != SQLITE_OK) {
      s->people = (PersonList){0};
      s->error = sqlite3_errmsg(s->db);
   }
   if (s->selected >= (int)s->people.len)
      s->selected = (int)s->people.len - 1;
   s->stale = false;
}

static void add_person(app_state *s) {
   s->tried = true;
   if (!s->name[0])
      return;

   arena_temp tmp = arena_temp_begin(&s->scratch);
   sql_allocator alloc = {arena_alloc_fn, &s->scratch};
   CreatePersonParams params = {
       .name = to_sql_text(s->name),
       .age = (sql_int64)s->age,
   };
   int rc;
   createPerson(alloc, s->db, &params, &rc);
   arena_temp_end(tmp);
   if (rc != SQLITE_OK) {
      s->error = sqlite3_errmsg(s->db);
      return;
   }

   s->name[0] = '\0';
   s->age = 30;
   s->tried = false;
   s->error = NULL;
   s->selected = (int)s->people.len; // the new row, last in id order
   s->stale = true;
}

static void delete_selected(app_state *s) {
   if (s->selected < 0 || s->selected >= (int)s->people.len)
      return;
   int rc = deletePerson(s->db, s->people.items[s->selected].id);
   if (rc != SQLITE_OK) {
      s->error = sqlite3_errmsg(s->db);
      return;
   }
   s->error = NULL;
   s->stale = true;
}

static void frame(cui_ctx *ui, void *user) {
   app_state *s = user;
   if (s->stale)
      reload_people(s);

   static const cui_table_column cols[] = {
       {"Name", CUI_FILL, CUI_TEXT_LEFT, false},
       {"Age", CUI_PX(80), CUI_TEXT_RIGHT, false},
   };
   const char *name_err = s->name[0] ? NULL : "Enter a name.";
   bool has_selection = s->selected >= 0;

   cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 24, .gap = 16,
              .bg = CUI_COLOR_BACKGROUND) {
      cui_heading(ui, "People", 3);

      cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_END) {
         int r =
             cui_input(ui, "name", s->name, sizeof s->name, .label = "Name",
                       .placeholder = "Ada Lovelace", .autofocus = true,
                       .width = CUI_FILL, .error = s->tried ? name_err : NULL);
         cui_number(ui, "age", &s->age, 0, 150, .label = "Age",
                    .width = CUI_PX(140));
         if (cui_button(ui, "Add person", .variant = CUI_BUTTON_PRIMARY,
                        .icon = CUI_ICON_PLUS) ||
             (r & CUI_SUBMITTED))
            add_person(s);
      }

      if (s->error)
         cui_alert(ui, s->error, .tone = CUI_TONE_DANGER);

      if (s->people.len == 0) {
         cui_empty_state(ui, "No people yet",
                         .description = "Add someone above; they are saved "
                                        "to the database straight away.");
      } else {
         cui_table(ui, "people", cols, 2, .selectable = true,
                   .height = CUI_FILL) {
            for (usize i = 0; i < s->people.len; i++) {
               Person *p = &s->people.items[i];
               if (cui_table_row(ui, (int)i == s->selected))
                  s->selected = (int)i;
               cui_table_cell_textf(ui, "%.*s", (int)p->name.len,
                                    (const char *)p->name.data);
               cui_table_cell_textf(ui, "%lld", (long long)p->age);
            }
         }
      }

      cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
         char count[32];
         snprintf(count, sizeof count, "%zu %s", s->people.len,
                  s->people.len == 1 ? "person" : "people");
         cui_muted(ui, count);
         cui_spacer(ui);
         if (cui_button(ui, "Delete person", .icon = CUI_ICON_TRASH_2,
                        .disabled = !has_selection,
                        .tooltip = "Delete the selected person",
                        .shortcut = "Del"))
            delete_selected(s);
      }
   }

   // Delete in the name field edits the text, not the list.
   if (has_selection && !cui_wants_keyboard(ui) &&
       cui_key_pressed(ui, CUI_KEY_DELETE))
      delete_selected(s);
}

int main(int argc, char *argv[]) {
   static app_state s = {.selected = -1, .age = 30, .stale = true};
   const char *path = argc > 1 ? argv[1] : default_db_path(&s.perm);
   if (open_db(&s, path) != SQLITE_OK) {
      sqlite3_close(s.db);
      return 1;
   }

   int rc = cui_app_run(&(cui_app_desc){.title = "People",
                                        .width = 560,
                                        .height = 520,
                                        .renderer = CUI_RENDERER_GPU},
                        frame, &s);

   arena_release(&s.scratch);
   arena_release(&s.perm);
   sqlite3_close(s.db);
   return rc;
}
