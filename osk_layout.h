#ifndef OSK_LAYOUT_H
#define OSK_LAYOUT_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include "vtree_types.h"

/* Geometry and colours of the on-screen keyboard.  Pure computation: no SDL
 * calls, no state, no allocation, so the host tests can run it without a
 * display.  Sizes come from the logical screen size and the footer height only,
 * never from the user's font sizes (fit-to-box model), so the box cannot
 * overflow however large the fonts are set. */

#define OSK_COLS       10      /* character columns */
#define OSK_CHAR_ROWS   4      /* character rows; row OSK_CHAR_ROWS is the action row */
#define OSK_ACT_COLS    3      /* TAB, SPACE, ENTER */

#define OSK_FONT_PX_MAX   128  /* no OSK font is asked for more than this many pixels */
#define OSK_SEL_RADIUS_ADD 2  /* a selected key's corner radius over its cap's */
#define OSK_BOX_BORDER     2

typedef struct {
    int kw;                    /* key pitch: one grid cell is kw by kw */
    int pad, gap, pop;         /* box padding, gap between caps, how far the selected key grows */
    int title_h, field_h;      /* heights of the title row and the text field */
    int key_px, key_sel_px;    /* font pixel sizes: key letters, the selected key's letter */
    int field_px, title_px;    /* ... the text field and action labels, the title row */
    int box_radius;
    int tab_radius, tab_border;/* layer tabs and the INS/OVR badge */
    int caret_thick;
    SDL_Rect box;              /* whole dialog, including its border */
    SDL_Rect title_row;        /* inside the box, inset by pad */
    SDL_Rect field;            /* the text field */
    SDL_Rect grid;             /* key grid origin, w = OSK_COLS * kw, h = (OSK_CHAR_ROWS + 1) * kw; 0 x 0 with the keys hidden */
    bool keys_shown;
    bool fits;                 /* false only if the smallest size (kw 16) still does not fit */
} OskLayout;

/* Lay the keyboard out for a screen_w by screen_h logical screen (already
 * swapped for rotation) with a footer bar footer_h high.  The size (kw, fonts,
 * width) is chosen for the keys shown and does not change when they are hidden;
 * hiding only makes the box shorter.  Inputs are clamped to 0..16384. */
void osk_layout_compute(int screen_w, int screen_h, int footer_h, bool keys_shown, OskLayout *out);

/* The key cap at (row, col), inset gap / 2 inside its cell.  row == OSK_CHAR_ROWS
 * is the action row: col 0 TAB (two cells), 1 SPACE (six), 2 ENTER (two).  An
 * out-of-range position gives an empty rect. */
SDL_Rect osk_layout_cap(const OskLayout *l, int row, int col);

/* The same cap grown by pop on every side: the selected key. */
SDL_Rect osk_layout_sel(const OskLayout *l, int row, int col);

/* Corner radius for a cap; SPACE becomes a pill. */
int osk_layout_cap_radius(const SDL_Rect *cap);

/* The title row: title on the left; on the right, from the right edge inwards,
 * the layer tabs (abc, ABC, !@# are tab 0, 1, 2: the OSKLayer values) and then the
 * INS/OVR badge.  Each tab and the badge is its text plus title_h / 2 wide,
 * title_h high, title_h / 3 apart.  Tabs are indexed by layer, left to right. */
typedef struct {
    SDL_Rect title;                 /* w == 0: hidden */
    bool     title_clipped;         /* title.w is less than the text; the caller ellipsises */
    bool     tab_shown[OSK_LAYER_COUNT];
    SDL_Rect tab[OSK_LAYER_COUNT];  /* valid where tab_shown */
    SDL_Rect badge;
} OskTitleFit;

/* Fit the title row into row (title_h high).  title_w, tab_text_w[] (one per layer)
 * and badge_text_w are measured text widths.  Priority when space is short: the
 * badge and the current tab (always shown, squeezed in proportion if even they do not
 * fit), then the other tabs, nearest the current one first and stopping at the first that does not fit, then the title: shown
 * whole if it fits, else clipped if at least title_h wide is left, else hidden.
 * Everything lies inside row. */
void osk_title_fit(const SDL_Rect *row, int title_h, int title_w, const int tab_text_w[],
                   int badge_text_w, int current_tab, OskTitleFit *out);

/* Colours, all derived from the theme.  alpha is 255 except box_fill, which keeps
 * the theme's MenuBg alpha. */
typedef struct {
    SDL_Color box_fill, box_edge;
    SDL_Color cap, cap_space;
    SDL_Color label;           /* key label */
    SDL_Color dim_label;       /* digit row and SPACE, on cap */
    SDL_Color dim_text;        /* title, inactive tabs, count; on box_fill */
    SDL_Color sel_fill, sel_label, sel_outline;
    SDL_Color tab_outline;     /* current tab's outline; its text is label, the other tabs' dim_text */
    /* INS/OVR badge.  Insert (the quiet default): outlined, outline and label in
     * dim_text, badge_filled false.  Overwrite: filled with the theme's marked
     * colour, label whichever of menu_bg and text contrasts more with it.  The
     * two differ in every theme, whatever link and marked look like. */
    bool      badge_filled;
    SDL_Color badge_fill;      /* overwrite only (insert: the box colour) */
    SDL_Color badge_outline;   /* insert only (overwrite: the fill) */
    SDL_Color badge_label;
    SDL_Color field_fill, field_edge, field_text;
} OskPalette;

/* Derived with the colour helpers of ui_colour.h (contrast is ui_contrast()). */
void osk_palette(const Theme *t, bool insert_mode, OskPalette *out);

#endif /* OSK_LAYOUT_H */
