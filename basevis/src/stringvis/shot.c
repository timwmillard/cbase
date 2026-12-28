// stringvis_shot: renders stringvis to a PNG with no window and no GPU.
//
// It runs the app's own frame function against a context drawn by CUI's
// software rasterizer, so the picture is what the window would show. Use it
// for documentation images, and in tests on machines with no display.
//
//   stringvis_shot out.png --steps 3,20,0 --home 1 --n 60 --light
//
// The STRINGVIS_* variables work here too; options given on the command line
// win.
#define STRINGVIS_NO_MAIN
#include "main.c"

#include <cui/cui_render.h>

static const char USAGE[] =
    "usage: stringvis_shot OUT.png [options]\n"
    "  --steps LIST    functions to chain, by number: 3,20,0\n"
    "  --example N     example source, from 0\n"
    "  --home N        how s is made: 0 string_view, 1 string_view_bytes,\n"
    "                  2 string_from, 3 S(literal)\n"
    "  --n N           length for string_view_bytes\n"
    "  --escapes       read the source as a C string literal\n"
    "  --source TEXT   the source text (after --example)\n"
    "  --reset         show the arena_reset view\n"
    "  --scroll N      scroll the memory map down N points\n"
    "  --split R       share of the height for the chain, 0.2 to 0.8\n"
    "  --light         light theme (default dark)\n"
    "  --size WxH      window size in points (default 1320x880)\n"
    "  --scale S       pixels per point (default 2)\n";

static bool option(int argc, char **argv, int *i, const char *name,
                   const char **value) {
   if (strcmp(argv[*i], name) != 0)
      return false;
   if (*i + 1 >= argc) {
      fprintf(stderr, "stringvis_shot: %s needs a value\n", name);
      exit(2);
   }
   *value = argv[++*i];
   return true;
}

int main(int argc, char **argv) {
   if (argc < 2 || argv[1][0] == '-') {
      fputs(USAGE, argc < 2 ? stderr : stdout);
      return argc < 2 ? 2 : 0;
   }
   const char *out = argv[1];
   int width = 1320, height = 880;
   float scale = 2;
   bool light = false;

   app_init(&app);
   for (int i = 2; i < argc; i++) {
      const char *v;
      if (option(argc, argv, &i, "--steps", &v)) {
         app.nsteps = 0;
         preload_steps(&app, v);
      } else if (option(argc, argv, &i, "--example", &v)) {
         load_example(&app, atoi(v) % (int)ARRAY_SIZE(EXAMPLES));
      } else if (option(argc, argv, &i, "--home", &v)) {
         app.home = atoi(v) % HOME_COUNT;
      } else if (option(argc, argv, &i, "--n", &v)) {
         app.view_n = (float)atoi(v);
      } else if (!strcmp(argv[i], "--escapes")) {
         app.escapes = true;
      } else if (option(argc, argv, &i, "--source", &v)) {
         snprintf(app.source, sizeof app.source, "%s", v);
      } else if (!strcmp(argv[i], "--reset")) {
         app.after_reset = true;
      } else if (option(argc, argv, &i, "--scroll", &v)) {
         app.start_scroll = atoi(v);
      } else if (option(argc, argv, &i, "--split", &v)) {
         app.split = (float)atof(v);
      } else if (!strcmp(argv[i], "--light")) {
         light = true;
      } else if (option(argc, argv, &i, "--size", &v)) {
         if (sscanf(v, "%dx%d", &width, &height) != 2 || width < 1 ||
             height < 1) {
            fprintf(stderr, "stringvis_shot: --size takes WxH, as 1320x880\n");
            return 2;
         }
      } else if (option(argc, argv, &i, "--scale", &v)) {
         scale = (float)atof(v);
      } else {
         fprintf(stderr, "stringvis_shot: unknown option %s\n%s", argv[i],
                 USAGE);
         return 2;
      }
   }
   if (scale <= 0)
      scale = 1;

   cui_sw_renderer *sw = cui_sw_create();
   cui_ctx *ui = cui_create(
       &(cui_ctx_desc){.renderer = cui_sw_iface(sw),
                       .theme = light ? CUI_THEME_LIGHT : CUI_THEME_DARK});
   cui_set_viewport(ui, (float)width, (float)height, scale);
   // Enough frames for layout to settle and for theme and scroll animations
   // to finish.
   for (int f = 0; f < 60; f++) {
      cui_begin_frame(ui, 1.0f / 60);
      frame(ui, &app);
      cui_end_frame(ui);
   }

   int pw = (int)((float)width * scale), ph = (int)((float)height * scale);
   usize stride = (usize)pw * 4;
   u8 *pixels = arena_alloc(&app.scratch, stride * (usize)ph);
   cui_sw_render(sw, cui_get_draw_data(ui), pixels, pw, ph, (int)stride,
                 CUI_SW_RGBA);
   bool ok = cui_write_png(out, pixels, pw, ph, (int)stride);
   if (ok)
      printf("stringvis_shot: wrote %s (%dx%d)\n", out, pw, ph);
   else
      fprintf(stderr, "stringvis_shot: could not write %s\n", out);

   cui_destroy(ui);
   cui_sw_destroy(sw);
   app_release(&app);
   return ok ? 0 : 1;
}
