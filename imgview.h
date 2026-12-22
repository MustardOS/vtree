#ifndef IMGVIEW_H
#define IMGVIEW_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The image viewer.  Its state is private to imgview.c. */

void imgview_open(AppContext *ctx, const char *path);
void imgview_close(AppContext *ctx);
void imgview_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now);
/* A button still held, repeating: as a press, but leaves a message box up. */
void imgview_handle_repeat(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now);
void imgview_draw(AppContext *ctx);

#endif /* IMGVIEW_H */
