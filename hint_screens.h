#ifndef HINT_SCREENS_H
#define HINT_SCREENS_H
/* hint_screens.h — what each screen keeps in its hint line, and how much of the footer a screen keeps for itself.
 *
 * One place for the numbers the screens pass (HintSpec.prot) and the test (tests/hint_markup_test.c, which lays
 * every shipped hint out with the same masks), so the two cannot drift apart.  Each mask is the set of tokens whose
 * segment is never dropped for width; the live value of Edit and Goto is protected by HintProtect.protect_value
 * instead, and a confirmation by protect_all.
 *
 * The widths in the HINT_FIT_* block are only what the test assumes: it has no fonts, so it models text, badges and
 * the status the text viewer draws at the right of its footer with plain numbers.  The model is approximate (an
 * average glyph, a fixed badge height), it shows whether a hint is wildly too long at 640 px, not that it fits on a
 * given font.  The screens themselves measure real text. */
#include "hint_markup.h"

#define HINT_BIT(t) (1u << (t))

/* Text viewer: Menu (Search when read-only) is kept; with matches shown, the case toggle X is kept in its place;
 * a modified file also keeps Start (Save) */
#define HINT_PROT_TXT_BROWSE       HINT_BIT(HT_MENU)
#define HINT_PROT_TXT_BROWSE_SAVE  (HINT_BIT(HT_MENU) | HINT_BIT(HT_START))
#define HINT_PROT_TXT_SEARCH       HINT_BIT(HT_X)
#define HINT_PROT_TXT_SEARCH_SAVE  (HINT_BIT(HT_X) | HINT_BIT(HT_START))
/* Hex viewer (Read): Goto is kept, and Save when the file is modified.  Edit and Goto protect the value */
#define HINT_PROT_HEX_READ         HINT_BIT(HT_MARK)
#define HINT_PROT_HEX_SAVE         (HINT_BIT(HT_MARK) | HINT_BIT(HT_START))
/* Image viewer: Zoom (the Y badge), or the image step (L1) when there is nothing to zoom */
#define HINT_PROT_IMG              HINT_BIT(HT_Y)
#define HINT_PROT_IMG_BROWSE       HINT_BIT(HT_L1)
/* Keyboard: the Hide / Show button; with the keys hidden also OK (the type button) */
#define HINT_PROT_OSK_KEYS         HINT_BIT(HT_OSK_TOGGLE)
#define HINT_PROT_OSK_HIDDEN       (HINT_BIT(HT_OSK_TOGGLE) | HINT_BIT(HT_OSK_TYPE))
/* Settings, Keys tab: Clear */
#define HINT_PROT_SET_KEYS         HINT_BIT(HT_Y)
/* A running job (paste, a Disk Info scan): Cancel; Disk Info otherwise: Close */
#define HINT_PROT_PROG_CANCEL      HINT_BIT(HT_BACK)
#define HINT_PROT_DISK_CLOSE       HINT_BIT(HT_MENU)

/* What the test assumes of the footer (see the note above): the margin each side, and the room the text viewer keeps
 * at the right for its status ("aa" alone, or "Search: 2/3 · aa") */
#define HINT_FIT_MARGIN_PX         8
#define HINT_FIT_MODAL_PX          480   /* a modal hint band at 640 px wide: the 560 px box less its padding, rounded down */
#define HINT_FIT_TXT_STATUS_PX     40
#define HINT_FIT_TXT_SEARCH_PX     190

#endif /* HINT_SCREENS_H */
