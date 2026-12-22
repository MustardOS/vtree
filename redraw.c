// redraw.c — when the main loop draws a frame
#include "redraw.h"

bool redraw_event_relevant(Uint32 type) {
    switch (type) {
    case SDL_QUIT:
    case SDL_KEYDOWN:
    case SDL_KEYUP:
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERDEVICEADDED:
    case SDL_CONTROLLERDEVICEREMOVED:
    case SDL_CONTROLLERDEVICEREMAPPED:
    case SDL_WINDOWEVENT:
    case SDL_DISPLAYEVENT:
    case SDL_RENDER_TARGETS_RESET:
    case SDL_RENDER_DEVICE_RESET:
    case SDL_APP_WILLENTERFOREGROUND:
    case SDL_APP_DIDENTERFOREGROUND:
        return true;
    default:
        return false;
    }
}

bool redraw_due(bool dirty, bool active, Uint32 now, Uint32 last_draw) {
    return dirty || active || now - last_draw >= REDRAW_HEARTBEAT_MS;
}
