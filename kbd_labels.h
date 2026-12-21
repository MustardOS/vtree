#ifndef KBD_LABELS_H
#define KBD_LABELS_H
/* kbd_labels.h — the label of a controller button in --keyb mode.
 *
 * In --keyb mode the keyboard produces controller buttons: main.c (logical_btn_from_keydown) turns a key into the
 * logical button of the action it is bound to (kbd_k_confirm -> k_confirm, ..., kbd_k_x -> X, kbd_k_start -> Start).
 * This is the reverse lookup, over the same nine pairs in the same order: which key produces this button.  The
 * label of that key is the configured kbd_label_* if it is set, else the key's SDL name.  A button no key
 * produces, or one whose only key is unbound, has no label ("?"); the hint line hides its segment.
 *
 * Pure apart from SDL_GetKeyName.  It does not read or change the input handling. */
#include "appcontext.h"

/* The label for btn from cfg's keyboard bindings: the configured label, else the key name, of the first key (in the
 * order of main.c's translation) whose logical button is btn.  An unbound key (SDLK_UNKNOWN) produces nothing, so its
 * entry is skipped even if it has a label, and so is a key already listed earlier (the earlier entry wins in the
 * translation).  Returns "?" if no usable entry is left, "---" for no button.  The pointer is valid until cfg
 * changes or SDL_GetKeyName is called again. */
const char *kbd_button_label(const AppConfig *cfg, SDL_GameControllerButton btn);

#endif /* KBD_LABELS_H */
