#ifndef REDRAW_H
#define REDRAW_H

/* When the main loop draws a frame.  It draws after input or window events,
 * while something is moving, and otherwise only as a slow heartbeat, so that an
 * idle screen costs little.  No state of its own. */

#include <SDL2/SDL.h>
#include <stdbool.h>

/* The longest time between frames.  It bounds how late a timed change (toast
 * expiry, caret blink, progress, scan dots) can appear. */
#define REDRAW_HEARTBEAT_MS 100
/* The sleep between event polls when no frame is due; it bounds input lag. */
#define REDRAW_IDLE_DELAY_MS 8

/* True if an event of this type can change what is on screen.  Stick, sensor,
 * mouse and touch events are not: nothing in vTree reads them. */
bool redraw_event_relevant(Uint32 type);

/* True if a frame is due: something changed (dirty), something is moving
 * (active), or the heartbeat has elapsed since last_draw.  Times are
 * SDL_GetTicks() values; the subtraction is safe across wrap-around. */
bool redraw_due(bool dirty, bool active, Uint32 now, Uint32 last_draw);

#endif /* REDRAW_H */
