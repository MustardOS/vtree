// kbd_labels.c — the label of a controller button: btn_label(), and in --keyb mode the key that produces it
// (see kbd_labels.h)
#include "kbd_labels.h"
#include "keyboard.h"
#include <string.h>

const char *kbd_button_label(const AppConfig *c, SDL_GameControllerButton btn) {
    if (btn == SDL_CONTROLLER_BUTTON_INVALID) return "---";
    // The same nine pairs, in the same order, as logical_btn_from_keydown() in main.c: the first key whose
    // logical button is btn is the one that produces it
    const struct { SDL_GameControllerButton logical; const char *label; SDL_Keycode key; } map[] = {
        { c->k_confirm,                   c->kbd_label_confirm, c->kbd_k_confirm },
        { c->k_back,                      c->kbd_label_back,    c->kbd_k_back },
        { c->k_menu,                      c->kbd_label_menu,    c->kbd_k_menu },
        { c->k_mark,                      c->kbd_label_mark,    c->kbd_k_mark },
        { c->k_pgup,                      c->kbd_label_pgup,    c->kbd_k_pgup },
        { c->k_pgdn,                      c->kbd_label_pgdn,    c->kbd_k_pgdn },
        { c->k_menu2,                     c->kbd_label_menu2,   c->kbd_k_menu2 },
        { SDL_CONTROLLER_BUTTON_X,        c->kbd_label_x,       c->kbd_k_x },
        { SDL_CONTROLLER_BUTTON_START,    c->kbd_label_start,   c->kbd_k_start },
    };
    const size_t n = sizeof(map) / sizeof(map[0]);
    for (size_t i = 0; i < n; i++) {
        if (map[i].key == SDLK_UNKNOWN) continue;             // an unbound key produces nothing, whatever its label says
        bool shadowed = false;                                // a key listed earlier wins in logical_btn_from_keydown()
        for (size_t j = 0; j < i; j++) if (map[j].key == map[i].key) shadowed = true;
        if (shadowed) continue;
        if (btn == map[i].logical) return map[i].label[0] ? map[i].label : SDL_GetKeyName(map[i].key);
    }
    return "?";
}

// A short, human-friendly label for a gamepad button; "back" is shown as "Select" to match common handheld
// labelling.  In --keyb mode the result may point into SDL's key-name buffer, which the next call can overwrite:
// two results must not be used in one expression (copy the first).
const char *btn_label(AppContext *ctx, SDL_GameControllerButton btn) {
    if (btn == SDL_CONTROLLER_BUTTON_INVALID) return "---";

    // In keyboard mode: the key that produces the button (its configured label, or its SDL name)
    if (ctx->config.cfg.keyboard_mode)
        return kbd_button_label(&ctx->config.cfg, btn);

    const char *s = SDL_GameControllerGetStringForButton(btn);
    if (!s) return "?";
    if (strcmp(s, "a")             == 0) return "A";
    if (strcmp(s, "b")             == 0) return "B";
    if (strcmp(s, "x")             == 0) return "X";
    if (strcmp(s, "y")             == 0) return "Y";
    if (strcmp(s, "start")         == 0) return "Start";
    if (strcmp(s, "guide")         == 0) return "Guide";
    if (strcmp(s, "back")          == 0) return "Select";
    if (strcmp(s, "leftshoulder")  == 0) return "L1";
    if (strcmp(s, "rightshoulder") == 0) return "R1";
    if (strcmp(s, "leftstick")     == 0) return "L3";
    if (strcmp(s, "rightstick")    == 0) return "R3";
    if (strcmp(s, "misc1")         == 0) return "Extra";
    return s;
}
