#ifndef SETTINGS_LAYOUT_H
#define SETTINGS_LAYOUT_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include "vtree_types.h"

/* Geometry, item list, scrolling and colours of the settings page.  Pure
 * computation: no SDL calls, no state, no allocation, so the host tests run it
 * without a display, all in integer arithmetic with half-up rounding.
 *
 * The page draws its text at the exact pixel sizes of the Font: List, Header and Menu
 * settings and is built around the heights of those fonts: a row is the List font's
 * height plus padding, the title band and the group headings the Header font's, the
 * tab band, the prompt and the toast the Menu font's.  Only the padding gives way
 * when the page does not fit, never a font.  The page unit u comes from the logical
 * screen size alone and sizes the screen metrics (margins, gaps, the scrollbar
 * lane); the footer is absolute and enters only through footer_h. */

#define SET_U_MIN             20
#define SET_U_MAX            200
#define SET_FONT_PX_MAX      128   /* no Settings font is asked for more pixels */
#define SET_MIN_VISIBLE_ROWS   3   /* the list holds at least a heading and this many rows, or the page is "not fitting" */
#define SET_DIM_MAX        16384   /* screen sizes and footer heights are clamped to 0..this */
#define SET_PAD_MIN            2   /* the least padding added to a font height */
#define SET_TABS               3
#define SET_MAX_ITEMS         48   /* headings + rows of one tab, with room to spare */

/* The three fonts that size the page: effective pixel size (1..128) and the
 * measured TTF_FontHeight (0 = not known: estimated from the size, (4 * px + 2) / 3
 * as the bundled font measures). */
typedef struct {
    int list_px, header_px, menu_px;
    int list_h, header_h, menu_h;
    int head_small_h;              /* height of the group heading font: small(header_px), 72% of it */
} SettingsFonts;

typedef struct {
    int w, h, footer_h;            /* inputs, clamped */
    int u;                         /* the screen-derived unit */
    int row_h;                     /* height of a row: List font height + pad */
    int head_u;                    /* height of the title band: Header font height + pad */
    int menu_u;                    /* height of the tab band, and of the toast: Menu font height + pad */
    int k;                         /* 0..1000: how much of the full padding was kept to fit the list */
    int pad;                       /* the padding added to each font height, SET_PAD_MIN..pad_full */
    /* Font pixel sizes: the inputs, passed through, and the two derived small ones */
    int row_px, row_small_px;      /* rows, values (List); keybind badge text (72% of it) */
    int title_px, head_small_px;   /* title and version (Header); group headings (72% of it) */
    int menu_px, menu_small_px;    /* tab labels, prompt, toast (Menu); L1/R1 badges (72% of it) */
    int head_h, row_gap;           /* heading item height: small heading font height + pad; gap inside a row's height */
    int margin, text_x, bar_w, gap;
    int scroll_w, scroll_pad, scroll_x, fill_r;   /* scrollbar lane; row fills end at fill_r */
    int value_r;                   /* right edge of the value column */
    int rule_thick, underline_thick;
    SDL_Rect title, tabs, list;    /* bands; list ends at h - footer_h */
    int sep_y;                     /* the rule between the tabs and the list */
    int toggle_w, toggle_h, knob_pad;
    int badge_h, badge_pad, badge_r;              /* keybind badges (List) */
    int tab_badge_h, tab_badge_pad, tab_badge_r;  /* L1/R1 badges (Menu) */
    int chev_h, chev_w, chev_stroke;
    int swatch_w, swatch_h;
    int chev_gap, sw_gap;          /* between a value and its chevrons, and between swatches */
    int action_h, action_r, action_border;
    bool fits;                     /* false only if even the least padding leaves less than a heading and 3 rows of
                                    * list; the page is then clipped, and at least the selected row is still drawn
                                    * (partly if need be) */
} SettingsLayout;

/* Lay the page out for a screen_w by screen_h logical screen with a footer bar
 * footer_h high.  Screen sizes and footer_h are clamped to 0..16384.
 *
 * The screen unit is u = clamp(min(3 * h / 40, 9 * w / 160), 20, 200), with no
 * shrinking.  The heights are font height + pad: row_h = FH_List + pad,
 * head_u = FH_Header + pad (the title band), head_h = FH_HeadSmall + pad (a group
 * heading, drawn in the small heading font), menu_u = FH_Menu + pad, where
 * pad(k) = 2 + ((pad_full - 2) * k + 500) / 1000 and k is the largest value in
 * 0..1000 for which the list holds a heading and 3 whole rows.  If even k = 0 does
 * not, fits is false (the page is drawn clipped).  pad_full (clamped to 2..200) is
 * the padding at ease: ui_scale_len(12).  The font sizes are never changed. */
void settings_layout_compute(int screen_w, int screen_h, int footer_h, int pad_full, const SettingsFonts *fonts,
                             SettingsLayout *out);

/* The tab bar: the shoulder-button badges at the two ends and the three tab labels
 * in equal slots between them.  l1_text_w, r1_text_w and label_w[] are measured
 * text widths (clamped to 0..65535).  Rects are in screen coordinates. */
typedef struct {
    SDL_Rect l1, r1;
    SDL_Rect slot[SET_TABS];       /* the equal slots */
    SDL_Rect label[SET_TABS];      /* centred in a slot, at most as wide as it */
    SDL_Rect underline[SET_TABS];  /* the slot inset, never narrower than the label */
} SettingsTabsFit;

void settings_tabs_fit(const SettingsLayout *l, int l1_text_w, int r1_text_w, const int label_w[SET_TABS],
                       SettingsTabsFit *out);

/* ---- The item list of one tab ---- */

typedef struct {
    bool heading;
    int  index;                    /* heading: group number; row: row number */
} SettingsItem;

/* Build the items of a tab with nrows rows: a heading before the row
 * group_first_row[g] of each group, then the rows in order.  The last two rows
 * (Save and Close) belong to no group.  Needs group_first_row[0] == 0, strictly
 * increasing, all below nrows - 2.  Returns the item count, or -1 if the groups
 * are invalid or cap is too small. */
int settings_items_build(const int *group_first_row, int ngroups, int nrows, SettingsItem *out, int cap);

/* Height of one item: head_h for a heading, row_h for a row. */
int settings_item_h(const SettingsLayout *l, const SettingsItem *it);

/* The item index of row `row`, or -1. */
int settings_item_of_row(const SettingsItem *items, int n, int row);

/* The first visible item for the selected item sel (a row's item), given the
 * previous first item: it scrolls only when sel would leave the view; the group
 * heading is shown with its first row when it fits; no space is left blank at the
 * end of the list when items above could fill it.  Result is in 0..n-1. */
int settings_scroll(const SettingsLayout *l, const SettingsItem *items, int n, int sel, int prev_top);

/* One past the last item fully visible from top.  A heading whose first row does
 * not fit is dropped (no orphan heading). */
int settings_visible_end(const SettingsLayout *l, const SettingsItem *items, int n, int top);

/* The scrollbar for the view starting at top.  Returns false (nothing to draw) if
 * everything fits.  The thumb is at least row_h / 2 tall, at the top of the track for
 * top == 0 and at the bottom for the last possible top. */
bool settings_scrollbar(const SettingsLayout *l, const SettingsItem *items, int n, int top,
                        SDL_Rect *track, SDL_Rect *thumb);

/* ---- A row ---- */

typedef enum {
    SET_KIND_VALUE,                /* int, cycle, language, font: text with chevrons */
    SET_KIND_PRESET,               /* the same plus five colour swatches */
    SET_KIND_PATH,                 /* text only */
    SET_KIND_KEYBIND,              /* outlined badge */
    SET_KIND_TOGGLE,               /* switch */
    SET_KIND_ACTION                /* centred label across the row */
} SettingsKind;

/* Where the parts of a row's right side go, from the right edge (value_r) inwards.
 * The chevrons and swatches are reserved whether or not the row is selected, so a
 * label's room never depends on the selection.  value_w is the measured text
 * width; the value is capped at 55% of the room between text_x and value_r
 * (keybind badges 40%).  Positions not used by the kind are -1. */
typedef struct {
    int label_max;                 /* width available to the label (ellipsised to it) */
    int block_x, block_w;          /* the whole right-hand block */
    int value_x, value_w;          /* the value text (value_w: capped) */
    int chev_left_x, chev_right_x; /* left edge of each chevron box, chev_w wide */
    int swatch_x;                  /* left edge of the first swatch */
    int badge_x, badge_w;          /* keybind badge */
    int toggle_x;                  /* toggle's left edge */
} SettingsRowSplit;

void settings_row_split(const SettingsLayout *l, SettingsKind kind, int value_w, SettingsRowSplit *out);

/* The widest value text a kind keeps (what settings_row_split caps value_w at):
 * 55% of the room, a keybind badge's text 40% less its padding, and never so much
 * that the label would have less than 25% of the room (the chevrons, swatches and
 * badges grow with the List font); 0 for toggles and actions, which have no value
 * text.  Callers ellipsise their text to this. */
int settings_value_cap(const SettingsLayout *l, SettingsKind kind);

/* ---- Prompt and toast ---- */

typedef struct {
    SDL_Rect box, stripe, prompt;
    SDL_Rect option[2];            /* full-width rows */
    bool prompt_small;             /* the prompt is drawn in the small font ... */
    bool prompt_ellipsis;          /* ... and still has to be ellipsised */
} SettingsModal;

/* The save prompt: its width follows the prompt text (measured in the Menu font and
 * in the small Menu font), between 10 menu_u and the screen less margins; the prompt
 * falls back to the small font, then to an ellipsis.  Its height (a stripe, the
 * prompt and two options) follows menu_u.  Centred above the footer. */
void settings_modal_layout(const SettingsLayout *l, int prompt_w_row, int prompt_w_small, SettingsModal *out);

/* The toast: menu_u high, as wide as the text needs (text_w, plus padding and the accent
 * bar) but at most the screen less margins, centred just above the footer.
 * text_ellipsis is set when the text will not fit.  text and bar rects are inside. */
typedef struct {
    SDL_Rect box, bar, text;
    bool text_ellipsis;
} SettingsToast;

void settings_toast_layout(const SettingsLayout *l, int text_w, SettingsToast *out);

/* ---- Colours ---- */

typedef struct {
    SDL_Color page, text, dim, rule, accent;
    SDL_Color sel_fill, sel_text, sel_dim, sel_accent, sel_accent_text;
    SDL_Color listen;                           /* "press a button" text, on sel_fill */
    SDL_Color track_on, knob_on, track_off, knob_off, track_grey, knob_grey;
    SDL_Color sb_track, sb_thumb, swatch_edge;
    SDL_Color modal_fill;                       /* keeps MenuBg's alpha; all others are opaque */
    SDL_Color modal_text, modal_dim, modal_edge, modal_stripe;
    SDL_Color modal_sel_fill, modal_sel_text, modal_sel_accent;
    SDL_Color toast_fill, toast_edge, toast_bar, toast_text;
} SettingsPalette;

void settings_palette(const Theme *t, SettingsPalette *out);

#endif /* SETTINGS_LAYOUT_H */
