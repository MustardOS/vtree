#ifndef MENU_H
#define MENU_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The context menu: the top menu, the system menu and the file operations
 * submenu, with the two-press confirmation of Delete.  All of its state is
 * private to menu.c, in ctx->menu.  It performs no file operations: what was
 * chosen is returned for the caller to carry out.  Every function but
 * menu_init() and menu_shutdown() requires a successful menu_init().  Main
 * thread only. */

/* Allocate ctx->menu.  Returns false, leaving ctx->menu NULL, if out of
 * memory. */
bool menu_init(AppContext *ctx);

/* Free ctx->menu and set it to NULL.  Safe if it is already NULL. */
void menu_shutdown(AppContext *ctx);

/* Enter MODE_CONTEXT_MENU from the menu key: the file operations in two menu
 * mode, otherwise the top menu. */
void menu_open(AppContext *ctx);

/* Enter MODE_CONTEXT_MENU showing the system menu (two menu mode). */
void menu_open_system(AppContext *ctx);

/* What the caller has to do after menu_handle_button(). */
typedef enum {
    MENU_DONE,        /* nothing */
    MENU_HOLD_UP,     /* start hold-repeat of the button named */
    MENU_HOLD_DOWN,
    MENU_COPY,
    MENU_CUT,
    MENU_PASTE,       /* only while the clipboard holds an operation */
    MENU_SYMLINK,     /* only while the clipboard holds a copy */
    MENU_RENAME,
    MENU_DELETE,      /* confirmed by a second press */
    MENU_NEW_FILE,
    MENU_NEW_DIR,
    MENU_SETTINGS,
    MENU_ABOUT,
    MENU_DISKINFO,
    MENU_EXIT
} MenuAction;

/* Handle a button press in MODE_CONTEXT_MENU.  Modals shown over the menu are
 * the caller's and take the press first.  Moving and closing are dealt with
 * here; a chosen item is returned, with the menu and the mode left as they
 * are. */
MenuAction menu_handle_button(AppContext *ctx, SDL_GameControllerButton btn);

/* One hold-repeat step. */
typedef enum {
    MENU_UP,
    MENU_DOWN
} MenuStep;

/* Apply one repeat step to the menu shown.  Silent. */
void menu_handle_repeat(AppContext *ctx, MenuStep step);

/* Draw the menu shown over the current frame; does not present it. */
void menu_draw(AppContext *ctx);

#endif /* MENU_H */
