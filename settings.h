#ifndef SETTINGS_H
#define SETTINGS_H

#include "appcontext.h"

/* The tabbed settings page.  All of its state (row tables, cursor, pending key
 * bindings, discard snapshot, save prompt and toast) is private to settings.c,
 * in ctx->settings.  Every function but settings_init() and
 * settings_shutdown() requires a successful settings_init(). */

/* Allocate ctx->settings.  Stores addresses of ctx->config.cfg members, so ctx
 * must not move afterwards.  Returns false, leaving ctx->settings NULL, if out
 * of memory. */
bool settings_init(AppContext *ctx);

/* Free ctx->settings and set it to NULL.  Safe if it is already NULL. */
void settings_shutdown(AppContext *ctx);

/* Enter MODE_SETTINGS on the first row of the first tab, remembering the
 * current configuration for discard. */
void settings_open(AppContext *ctx);

/* Handle a button press in MODE_SETTINGS.  Returns true if it was D-pad up or
 * down moving the row cursor, in which case the caller starts hold-repeat. */
bool settings_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* One hold-repeat step.  Only D-pad up and down do anything. */
void settings_handle_repeat(AppContext *ctx, SDL_GameControllerButton btn);

/* Call once per frame, before anything is drawn, while the page is shown: brings
 * the layout and the settings fonts up to date (changing the fonts drops the
 * text cache, which must not happen between queued draws).  Safe before
 * settings_init() has run (does nothing). */
void settings_prepare(AppContext *ctx);

/* Draw the page; does not present the frame. */
void settings_draw(AppContext *ctx);

#endif /* SETTINGS_H */
