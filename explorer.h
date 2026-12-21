#ifndef EXPLORER_H
#define EXPLORER_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The file explorer: drawing the panes, footer, badges and toast, and list
 * navigation, marking, paging and entering folders.  The panes themselves stay
 * in ctx->explorer; only the toast is private to explorer.c.  Menus and modals
 * are not part of it.  Every function requires the fonts to have been opened
 * and the icons loaded.  Main thread only. */

/* What the caller has to do after explorer_handle_button(). */
typedef enum {
    EXPLORER_DONE,              /* nothing */
    EXPLORER_HOLD_UP,           /* start hold-repeat of the button named */
    EXPLORER_HOLD_DOWN,
    EXPLORER_HOLD_PAGE_UP,
    EXPLORER_HOLD_PAGE_DOWN,
    EXPLORER_OPEN               /* offer to open the active pane's selected entry */
} ExplorerResult;

/* One hold-repeat step. */
typedef enum {
    EXPLORER_UP,
    EXPLORER_DOWN,
    EXPLORER_LEFT,
    EXPLORER_RIGHT,
    EXPLORER_PAGE_UP,
    EXPLORER_PAGE_DOWN
} ExplorerStep;

/* Handle a button press in MODE_EXPLORER.  The menu buttons and the dismissal
 * of any modal are the caller's, and must be dealt with first. */
ExplorerResult explorer_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* Apply one repeat step to the active pane.  Silent. */
void explorer_handle_repeat(AppContext *ctx, ExplorerStep step);

/* The panes on screen, as the index range [*first, *end) into
 * ctx->explorer.panes: both, or with Single Pane on only the active one.  Code
 * that acts on or counts marked entries must use this, so that marks left in a
 * hidden pane are never acted on or counted (a later reload still clears
 * them).  Needs neither fonts nor icons. */
void explorer_visible_panes(const AppContext *ctx, int *first, int *end);

/* Clear the frame and draw the panes, footer, marked count and clipboard badge,
 * scrolling each pane drawn so that its selection is visible.  Does not present
 * the frame; overlays go on top. */
void explorer_draw(AppContext *ctx);

/* Show msg above the footer for a short time.  It is copied, and cut if long. */
void explorer_show_toast(const char *msg);

/* Draw the toast, if one is still due; call after all other overlays. */
void explorer_draw_toast(AppContext *ctx);

#endif /* EXPLORER_H */
