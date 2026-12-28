#include "vis.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

int vis_run(const char *title, void (*frame)(cui_ctx *ui, void *user),
            void *user) {
   return cui_app_run(&(cui_app_desc){.title = title,
                                      .width = 1320,
                                      .height = 880,
                                      .min_width = 900,
                                      .min_height = 600,
                                      .follow_system_theme = true,
                                      .renderer = CUI_RENDERER_GPU},
                      frame, user);
}

const char *vis_text(cui_ctx *ui, const char *fmt, ...) {
   char buf[512];
   va_list args;
   va_start(args, fmt);
   vsnprintf(buf, sizeof buf, fmt, args);
   va_end(args);
   return cui_frame_strdup(ui, buf);
}

void vis_header(cui_ctx *ui, const char *title, const char *subtitle) {
   cui_row(ui, .gap = 12) {
      cui_heading(ui, title, 2);
      cui_secondary(ui, subtitle);
   }
}

int vis_env_int(const char *name) {
   const char *v = getenv(name);
   int n = v ? atoi(v) : 0;
   return n > 0 ? n : 0;
}
