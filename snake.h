#ifndef SNAKE_H
#define SNAKE_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The snake easter egg.  Its state is private to snake.c. */

void snake_enter(AppContext *ctx);
void snake_handle_button(AppContext *ctx, SDL_GameControllerButton btn);
void snake_tick(AppContext *ctx, Uint32 now);
void snake_draw(AppContext *ctx);

#endif /* SNAKE_H */
