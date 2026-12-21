#ifndef HEXVIEW_H
#define HEXVIEW_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The hex viewer / editor.  Its state is private to hexview.c. */

void hexview_open(AppContext *ctx, const char *path);
void hexview_close(AppContext *ctx);
void hexview_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now);
void hexview_draw(AppContext *ctx);

#endif /* HEXVIEW_H */
