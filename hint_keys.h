#ifndef HINT_KEYS_H
#define HINT_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include "appcontext.h"
#include "hint_markup.h"

/* What a hint token shows on its key badge: the button it names, as the input handlers test it,
 * and that button's label under the current bindings (so a rebind shows on the next frame, and
 * --keyb mode shows key names).  Resolved every time it is asked, nothing is cached here. */

/* The button token t stands for: the configured button for confirm, back, menu, menu2, mark,
 * pgup, pgdn and the keyboard's own keys; the fixed one for x, y, start, select, l1, r1.
 * False for tokens that are not buttons (val, ud, lr). */
bool hint_key_button(const AppContext *ctx, HintToken t, SDL_GameControllerButton *out);

/* The labels of token t's badge: full (cap fcap) and short (cap scap).  The short one is
 * the language's short form for the buttons that have one (Start, Select: keys
 * Hint_ShortStart, Hint_ShortSelect) and the full label for the rest.  Control bytes are
 * shown as '?' and a label cut mid-character is trimmed.  Returns false if the badge cannot
 * be shown: the button is unbound or unknown to the keyboard mode ("?", "---", empty). */
bool hint_key_label(AppContext *ctx, HintToken t, char *full, size_t fcap, char *shrt, size_t scap);

#endif /* HINT_KEYS_H */
