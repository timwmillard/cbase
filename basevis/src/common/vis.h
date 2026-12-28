// vis — what every basevis app shares: the window, the page header and
// formatted labels.
#ifndef VIS_H
#define VIS_H

#include "base.h"

#include <cui/cui.h>
#include <cui/cui_app.h>

// Opens the app's window and runs `frame` until it closes. Every app gets
// the same size, renderer and theme handling.
int vis_run(const char *title, void (*frame)(cui_ctx *ui, void *user),
            void *user);

// Formatted text that lives until the end of the frame, for CUI labels
// (CUI lays out after the frame function returns, so stack buffers won't do).
PRINTF_LIKE(2, 3)
const char *vis_text(cui_ctx *ui, const char *fmt, ...);

// The page title and the one-line description beside it.
void vis_header(cui_ctx *ui, const char *title, const char *subtitle);

// A non-negative integer from the environment, or 0. The apps use one to
// open partway through their guided tour (handy with CUI_SCREENSHOT).
int vis_env_int(const char *name);

#endif
