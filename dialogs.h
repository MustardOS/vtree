#ifndef DIALOGS_H
#define DIALOGS_H

#include "appcontext.h"

/* The open-as chooser, the message box, the file info box and the about box.
 * All of their state is private to dialogs.c, in ctx->dialogs.  Every function
 * but dialogs_init() and dialogs_shutdown() requires a successful
 * dialogs_init().  Main thread only. */

/* Size of the message box text including the NUL; longer text is cut. */
#define DIALOGS_MESSAGE_MAX 256

/* Allocate ctx->dialogs.  Returns false, leaving ctx->dialogs NULL, if out of
 * memory. */
bool dialogs_init(AppContext *ctx);

/* Free ctx->dialogs and set it to NULL.  Safe if it is already NULL. */
void dialogs_shutdown(AppContext *ctx);

/* Show the message box.  Both strings are copied. */
void dialogs_message_open(AppContext *ctx, const char *title, const char *text);

/* Show the message box saying that failed of the total chosen items had a
 * problem.  The details are in the log. */
void dialogs_failures_open(AppContext *ctx, int failed, int total);

/* The editors' "save before closing?" prompt: Save, Discard or Cancel, with
 * Save selected when it opens. */
typedef enum {
    DIALOGS_UNSAVED_WAIT,      /* still open */
    DIALOGS_UNSAVED_SAVE,
    DIALOGS_UNSAVED_DISCARD,
    DIALOGS_UNSAVED_CANCEL
} DialogsUnsavedAction;

void dialogs_unsaved_open(AppContext *ctx);
bool dialogs_unsaved_is_active(AppContext *ctx);

/* Handle a button press while dialogs_unsaved_is_active().  Any answer but
 * WAIT has closed the prompt; the caller acts on it.  Back and the menu key
 * answer CANCEL. */
DialogsUnsavedAction dialogs_unsaved_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* For the editors, whose modes dialogs_draw() leaves alone: draw the prompt or
 * the message box if shown; does not present the frame. */
void dialogs_editor_draw(AppContext *ctx);

/* What the caller must do after a button press in the open-as chooser. */
typedef enum {
    DIALOGS_OPEN_NONE,   /* nothing */
    DIALOGS_OPEN_TEXT,
    DIALOGS_OPEN_HEX,
    DIALOGS_OPEN_IMAGE,
    DIALOGS_OPEN_EXEC    /* run the chosen shell script */
} DialogsOpenAction;

/* Enter MODE_VIEW_CHOOSE, offering the actions that suit path.  name is its
 * file name, by which the type is judged.  Hides the file info box. */
void dialogs_chooser_open(AppContext *ctx, const char *path, const char *name);

/* Handle a button press in MODE_VIEW_CHOOSE.  Cancelling and file info are
 * dealt with here (both return to MODE_EXPLORER); any other choice is returned
 * for the caller to perform on dialogs_chooser_path(). */
DialogsOpenAction dialogs_chooser_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* The path given to the last dialogs_chooser_open().  Borrowed: valid until
 * the next call of it or dialogs_shutdown(). */
const char *dialogs_chooser_path(AppContext *ctx);

/* Show the about box. */
void dialogs_about_open(AppContext *ctx);

/* Hide the about box, leaving the state of its button combination as it is. */
void dialogs_about_hide(AppContext *ctx);

/* True while the about box is shown. */
bool dialogs_about_is_active(AppContext *ctx);

/* Handle a button press while dialogs_about_is_active().  Holding R1, then
 * pressing D-pad up and A, hides the box and returns true: the caller must then
 * start the snake game.  R1 alone waits for its release; any other press hides
 * the box. */
bool dialogs_about_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* Handle any button release; releasing R1 hides the about box unless the
 * combination has fired.  Does nothing while the box is hidden. */
void dialogs_about_handle_release(AppContext *ctx, SDL_GameControllerButton btn);

/* Draw the about box, which the caller must know to be active; does not present
 * the frame. */
void dialogs_about_draw(AppContext *ctx);

/* True while the message box is shown or waiting to be drawn. */
bool dialogs_message_is_active(AppContext *ctx);

/* Dismiss the message box or, failing that, the file info box.  Returns false
 * if neither was shown, so the button press is still unused.  A message box
 * that has not been drawn yet stays, but the press counts as used. */
bool dialogs_dismiss(AppContext *ctx);

/* Draw the chooser, message box and file info box as due in the current mode;
 * does not present the frame. */
void dialogs_draw(AppContext *ctx);

#endif /* DIALOGS_H */
