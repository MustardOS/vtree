#ifndef DISKINFO_H
#define DISKINFO_H

#include "appcontext.h"

/* The disk information modal: partition list, directory-size drill-down, the
 * result cache and the background scan thread.  All of its state is private to
 * diskinfo.c, in ctx->diskinfo.  Every function but diskinfo_init() and
 * diskinfo_shutdown() requires a successful diskinfo_init(). */

/* Allocate ctx->diskinfo.  Returns false, leaving ctx->diskinfo NULL, if out
 * of memory. */
bool diskinfo_init(AppContext *ctx);

/* Abort and join any scan, then free ctx->diskinfo and set it to NULL.  Safe
 * if it is already NULL. */
void diskinfo_shutdown(AppContext *ctx);

/* Discard cached results, read the partition list and show the modal. */
void diskinfo_open(AppContext *ctx);

/* True while the modal is shown; it then takes all button presses. */
bool diskinfo_is_active(AppContext *ctx);

/* Handle a button press while the modal is shown.  May close it. */
void diskinfo_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* True while the modal is shown and a finished scan waits to be collected, so
 * a frame should be drawn now. */
bool diskinfo_results_ready(AppContext *ctx);

/* Draw the modal; does not present the frame.  This is also where a finished
 * scan is collected, so it must be called in every frame drawn while the modal
 * is shown. */
void diskinfo_draw(AppContext *ctx);

#endif /* DISKINFO_H */
