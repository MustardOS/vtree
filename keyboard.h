#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The on-screen keyboard (state in ctx->input) and the button names used in
 * key hints. */

const char *btn_label(AppContext *ctx, SDL_GameControllerButton btn);
void osk_enter(AppContext *ctx, const char *dir, const char *filename);
void osk_enter_tv(AppContext *ctx, const char *line_text);
void osk_enter_search(AppContext *ctx, const char *query);
void osk_enter_new(AppContext *ctx, const char *dir, bool is_dir);
void osk_enter_path(AppContext *ctx, char *target, const char *current_val);
void osk_backspace(AppContext *ctx);
void osk_move(AppContext *ctx, int dr, int dc);
void osk_cursor_left(AppContext *ctx);
void osk_cursor_right(AppContext *ctx);
/* Call once per frame, before anything is drawn, while the OSK is shown: opens
 * or resizes the keyboard's fonts.  draw_osk() never does, so it cannot drop
 * cached textures in the middle of a frame (without a prepare it falls back to
 * the main fonts). */
void osk_prepare(AppContext *ctx);
void draw_osk(AppContext *ctx);

/* The hold-repeat the caller has to start after osk_handle_button(). */
typedef enum {
    OSK_DONE,               /* none */
    OSK_HOLD_UP,            /* of the D-pad direction named */
    OSK_HOLD_DOWN,
    OSK_HOLD_LEFT,
    OSK_HOLD_RIGHT,
    OSK_HOLD_BKSP,          /* of backspace */
    OSK_HOLD_CARET_LEFT,    /* of L1 */
    OSK_HOLD_CARET_RIGHT    /* of R1 */
} OskResult;

/* Handle a button press in MODE_OSK. */
OskResult osk_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

#endif /* KEYBOARD_H */
