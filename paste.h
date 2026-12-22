#ifndef PASTE_H
#define PASTE_H

#include "appcontext.h"

/* Paste (copy/move) of the clipboard: the destination picker, the conflict
 * prompt, the background thread and its progress overlay.  All of its state is
 * private to paste.c, in ctx->paste; the clipboard itself stays in
 * ctx->clipboard.  Every function but paste_init() and paste_shutdown()
 * requires a successful paste_init().  Main thread only. */

/* Allocate ctx->paste.  Returns false, leaving ctx->paste NULL, if out of
 * memory. */
bool paste_init(AppContext *ctx);

/* If a paste thread has not been collected by paste_poll(), request an abort
 * and join it (an aborted cross-device move keeps its source), then free
 * ctx->paste and set it to NULL.  Safe if it is already NULL. */
void paste_shutdown(AppContext *ctx);

/* "Paste" chosen from the File menu: show the destination picker or the
 * conflict prompt if one is needed, otherwise start the thread.  A folder is
 * never pasted into itself or anything inside it: the whole paste is refused
 * with a message and the clipboard kept.  So is one where Overwrite would write
 * into something on the clipboard, by way of a symlink at the destination or a
 * destination folder that holds a source; other merges go ahead.  It is also
 * refused if a folder that has to be checked for this cannot be read. */
void paste_request(AppContext *ctx);

/* Show the destination picker on behalf of "Symlink". */
void paste_choose_symlink_dest(AppContext *ctx);

/* Hide the destination picker and forget that it was for a symlink. */
void paste_dest_close(AppContext *ctx);

/* Hide the conflict prompt. */
void paste_conflict_close(AppContext *ctx);

/* True while the destination picker or the conflict prompt is shown; it then
 * takes all button presses. */
bool paste_modal_is_active(AppContext *ctx);

/* Handle a button press while paste_modal_is_active().  Returns the pane in
 * which the caller must now create symlinks (the picker was confirmed for
 * "Symlink"), otherwise -1. */
int paste_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* Draw whichever of the picker, the prompt and the progress overlay are due;
 * does not present the frame. */
void paste_draw(AppContext *ctx);

/* True from the start of the thread until paste_poll() has collected it. */
bool paste_is_running(AppContext *ctx);

/* Ask the running thread to stop. */
void paste_abort_request(AppContext *ctx);

/* Call once per main-loop iteration.  When the thread has finished: join it,
 * empty the clipboard, reload both panes and return to the explorer (if the
 * thread refused the paste, having created nothing, because a source holds the
 * destination, a source would be written into, a folder could not be examined,
 * or for lack of memory: keep the clipboard and show why).  Returns true if it
 * collected the thread, which changes what is on screen. */
bool paste_poll(AppContext *ctx);

#endif /* PASTE_H */
