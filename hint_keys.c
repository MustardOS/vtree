// hint_keys.c — the button and label behind a hint token (see hint_keys.h)
#include "hint_keys.h"
#include "keyboard.h"
#include "lang.h"
#include <string.h>

bool hint_key_button(const AppContext *ctx, HintToken t, SDL_GameControllerButton *out) {
    const AppConfig *c = &ctx->config.cfg;
    SDL_GameControllerButton b;
    switch (t) {
    case HT_CONFIRM:    b = c->k_confirm; break;
    case HT_BACK:       b = c->k_back; break;
    case HT_MENU:       b = c->k_menu; break;
    case HT_MENU2:      b = c->k_menu2; break;
    case HT_MARK:       b = c->k_mark; break;
    case HT_PGUP:       b = c->k_pgup; break;
    case HT_PGDN:       b = c->k_pgdn; break;
    case HT_X:          b = SDL_CONTROLLER_BUTTON_X; break;
    case HT_Y:          b = SDL_CONTROLLER_BUTTON_Y; break;
    case HT_START:      b = SDL_CONTROLLER_BUTTON_START; break;
    case HT_SELECT:     b = SDL_CONTROLLER_BUTTON_BACK; break;
    case HT_L1:         b = SDL_CONTROLLER_BUTTON_LEFTSHOULDER; break;
    case HT_R1:         b = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER; break;
    case HT_OSK_TYPE:   b = c->osk_k_type; break;
    case HT_OSK_BKSP:   b = c->osk_k_bksp; break;
    case HT_OSK_SHIFT:  b = c->osk_k_shift; break;
    case HT_OSK_CANCEL: b = c->osk_k_cancel; break;
    case HT_OSK_TOGGLE: b = c->osk_k_toggle; break;
    case HT_OSK_INS:    b = c->osk_k_ins; break;
    default:            return false;
    }
    if (out) *out = b;
    return true;
}

// A label for display: control bytes as '?', a label cut mid-character trimmed
static void clean_label(const char *src, char *dst, size_t cap) {
    if (cap == 0) return;
    text_fit_sanitise(src, dst, cap);
}

bool hint_key_label(AppContext *ctx, HintToken t, char *full, size_t fcap, char *shrt, size_t scap) {
    if (fcap == 0 || scap == 0) return false;            // no room for even an empty label
    full[0] = '\0';
    shrt[0] = '\0';
    SDL_GameControllerButton b;
    if (!hint_key_button(ctx, t, &b)) return false;
    const char *raw = btn_label(ctx, b);
    // A label of "?" (no key or button produces it), "---" (no button) or "" (an empty key name) means the badge
    // cannot be shown: the segment is hidden
    if (!raw || raw[0] == '\0' || strcmp(raw, "?") == 0 || strcmp(raw, "---") == 0) return false;
    clean_label(raw, full, fcap);
    if (full[0] == '\0') return false;

    // The short form: the language's own for the buttons that have one, else the full label
    // (chosen by the button the token stands for: the Start and Select buttons.  The short form replaces only the
    // long default label, "Start" or "Select", also in --keyb mode, where the label is the configured one or a key
    // name ("Insert", "Tab", "Ins"): a label that is anything else is already what the user chose and stays)
    const char *short_src = raw;
    if (b == SDL_CONTROLLER_BUTTON_START && strcmp(raw, "Start") == 0) short_src = tr("Hint_ShortStart");
    else if (b == SDL_CONTROLLER_BUTTON_BACK && strcmp(raw, "Select") == 0) short_src = tr("Hint_ShortSelect");
    clean_label(short_src, shrt, scap);
    if (shrt[0] == '\0' || strlen(shrt) > strlen(full)) { strncpy(shrt, full, scap - 1); shrt[scap - 1] = '\0'; }
    return true;
}
