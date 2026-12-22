#ifndef FONTS_H
#define FONTS_H

#include "appcontext.h"
#include <stddef.h>

/* The font file list (fonts/ next to the executable and, with
 * cfg.show_system_fonts, the system font folder; see font_list.h) and the
 * selection in it.  Both are private to fonts.c.  The five TTF_Font handles live in ctx->render;
 * these functions open, reopen and close them.  TTF_Init() must have been
 * called, and TTF_Quit() must not be until after fonts_close(). */

/* Build the sorted list from ctx->render.exe_dir (which must already be set)
 * and select cfg.font_path, or the default (the first file) if it is not there.
 * Sets render.font_path if any font was found. */
void fonts_scan(AppContext *ctx);

/* Whether there is a system font folder to offer. */
bool fonts_system_available(void);

/* Apply a change of cfg.show_system_fonts: rescan, select and load.  Turning it
 * off while a system font is in use selects the default and writes it to
 * cfg.font_path.  A font that will not load leaves a working one in use. */
void fonts_set_system(AppContext *ctx);

/* Debug log of the list, marking the selected entry. */
void fonts_log_list(void);

/* Loading is all or nothing: the five handles change only if all five open. */

/* Work out the effective font sizes (ctx->render.ui, from render.view_w/view_h
 * and cfg.font_override[]; the view size must be set), then open the five handles
 * from the selected file at them, or else from the first of the following files that
 * loads, which then becomes the selection (cfg.font_path is left alone).  With no
 * loadable font, logs a warning and leaves the handles NULL.  If nothing opens at
 * the configured sizes and some role has an override, it tries once more with every
 * role auto (render.ui then shows those sizes; the stored overrides are left alone). */
void fonts_open(AppContext *ctx);

/* Recompute render.ui and reopen the handles from the selected file at the new
 * sizes, dropping the glyph cache.  On failure the old handles are kept, render.ui
 * goes back to what it was and the selection returns to the file they came from.
 * With no font files only the sizes are recomputed.  Returns true if the fonts were
 * reopened at the new sizes, false if they would not open (render.ui and the handles
 * are then as before): the caller whose change caused it should put that change back. */
bool fonts_reload(AppContext *ctx);

/* fonts_reload() only if something differs: the sizes recomputed from the view and
 * the overrides, or the selected file against the one the handles came from.  The
 * same result as fonts_reload(); true with no work done when nothing changed. */
bool fonts_refresh(AppContext *ctx);

/* Changes whenever the five main handles are reopened (a font file or size
 * change); for caches of measurements made with them. */
unsigned fonts_main_generation(void);

/* Close the non-NULL handles, the sized sets' included.  The pointers are left
 * stale: teardown only. */
void fonts_close(AppContext *ctx);

/* The keyboard's four handles (ctx->render.font_osk, OSK_FONT_*), at the given
 * pixel sizes, opened from the file the five main handles came from.  Cheap
 * when nothing changed (a few integer compares), so it can be called every
 * frame.  Returns true if all four are open at those sizes.  Otherwise (no main
 * font, or a failed open, logged once per request and not retried until the
 * request or the main fonts change) they are all closed and NULL, and the caller
 * falls back to the main fonts.  Every change drops the glyph cache. */
bool fonts_osk_ensure(AppContext *ctx, const int px[OSK_FONT_COUNT]);

/* Changes whenever the keyboard's handles are opened, replaced or closed;
 * for caches of text measurements. */
unsigned fonts_osk_generation(void);

/* The app-wide small handles (ctx->render.font_small, FONT_SMALL_*), the
 * same way as the keyboard's: same file as the main handles, cheap when
 * unchanged, failure logged once and not retried, all closed and NULL on
 * failure (the caller falls back to the main fonts), glyph cache dropped on
 * every change.  Roles asked for the same pixel size share one handle (so the
 * pointers can be equal, and each is closed once).  Call it before anything is
 * drawn in the frame. */
bool fonts_small_ensure(AppContext *ctx, const int px[FONT_SMALL_COUNT]);
unsigned fonts_small_generation(void);
/* Move the selection by dir (wrapping), skipping files that will not load, and
 * update cfg.font_path and render.font_path.  Returns false, changing nothing,
 * with no fonts or if none loads. */
bool fonts_cycle(AppContext *ctx, int dir);

/* Path of the selected file, or "" with no fonts, for fonts_restore().  Borrowed
 * until the list is rebuilt. */
const char *fonts_selected_path(void);

/* Select a previously saved path (rescanning first if cfg.show_system_fonts has
 * changed) or, if it is gone, what cfg.font_path names, and resync
 * render.font_path.  Does not reload the handles. */
void fonts_restore(AppContext *ctx, const char *path);

/* The config.ini value of the selected file, or NULL with no fonts.  Borrowed
 * until the list is rebuilt. */
const char *fonts_current_name(void);

/* The selected font's own name, for showing (see font_name.h), or NULL with no
 * fonts.  Borrowed until the next call or rescan.  Only the selected file is
 * opened, once, when the selection has changed.  config.ini keeps
 * fonts_current_name(). */
const char *fonts_current_display_name(void);

/* The bundled fixed-width font's path in out, or the selected font's if the
 * bundled file is absent.  False with neither. */
bool fonts_fixed_path(const AppContext *ctx, char *out, size_t cap);

#endif /* FONTS_H */
