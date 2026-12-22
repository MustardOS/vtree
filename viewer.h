#ifndef VIEWER_H
#define VIEWER_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The text viewer / editor.  Its state is private to viewer.c.  The text is
 * held from viewer_open() until the viewer is left; viewer_close() frees it and
 * may be called at any time. */

void        viewer_open(AppContext *ctx, const char *path);
void        viewer_close(AppContext *ctx);
void        viewer_osk_commit(AppContext *ctx, const char *new_text);
void        viewer_osk_cancel(AppContext *ctx);   /* back from the keyboard, text kept */
bool        viewer_osk_is_pending(void);
int         viewer_osk_line_index(void);
const char *viewer_get_line(int idx);
void        viewer_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now);
void        viewer_draw(AppContext *ctx);
bool        viewer_search_osk_is_pending(void);
const char *viewer_search_current_query(void);
void        viewer_search_commit(AppContext *ctx, const char *query);

#endif /* VIEWER_H */
