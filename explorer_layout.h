#ifndef EXPLORER_LAYOUT_H
#define EXPLORER_LAYOUT_H

#include <SDL2/SDL_rect.h>
#include <stdbool.h>
#include "flat_palette.h"
#include "ui_scale.h"

/* Geometry, scrolling, scrollbar, header and footer fitting and the row look of the
 * explorer's Flat render.  Pure computation (no SDL calls, no state, no allocation),
 * all in integers, so the host tests run it without a display.  The renderer in
 * explorer.c measures the texts, asks this module where everything goes, and draws.
 *
 * Inputs are clamped to 0..EXP_DIM_MAX, so nothing overflows, and every rectangle it
 * returns is inside the view.
 *
 * Draw order: the panes (title bands and rows), then the divider, then the footer.  The
 * divider is drawn after the panes because it lies over their adjoining edges. */

#define EXP_DIM_MAX 16384

/* The pixel metrics the layout is made from.  exp_metrics() fills them from the
 * screen scale and the measured heights; tests may build their own. */
typedef struct {
    int item_h;        /* a row: list font height + len(6) */
    int head_h;        /* a pane's title band (ui_header_bar_h) */
    int foot_h;        /* the footer band (ui_footer_bar_h) */
    int inset;         /* from a pane's left edge to its icons and title: len(5) */
    int icon_pad;      /* above and below an icon in its row: len(3) */
    int icon_gap;      /* from an icon to its name: len(10) */
    int sb_w, sb_pad;  /* scrollbar lane width and its distance from the pane's right edge: len(4), len(2) */
    int rule;          /* hairlines: len(1) */
    int thumb_min;     /* the shortest scrollbar thumb: max(item_h / 2, len(12)) */
    int gap;           /* between footer items and between title and parent path: len(16) */
    int min_path;      /* the parent path is shown only if it gets at least this much: len(40) */
    int min_name;      /* the footer name keeps at least this much, or items are dropped: len(80) */
    int bar_w;         /* the selected row's accent bar: len(3) */
    int check_sz;      /* a row's check mark box: max(len(10), item_h * 4 / 10) */
    int check_gap;     /* around a row's check mark: len(8) */
    int underline_h;   /* the active pane's title underline (if used): len(2) */
    int foot_check_sz; /* the footer's check mark box: max(len(8), foot_h * 36 / 100) */
    int foot_check_gap;/* between it and the marked count: len(6) */
} ExpMetrics;

/* The metrics for a screen scale ui, a list font of height list_fh (0 = its px), and the bars. */
void exp_metrics(const UiScale *ui, int list_fh, int head_h, int foot_h, ExpMetrics *out);

#define EXP_MAX_PANES 2

typedef struct {
    SDL_Rect area;     /* the pane, from the top of the view to the footer */
    SDL_Rect head;     /* title band */
    SDL_Rect list;     /* rows: the rest of the pane (names stop at the scrollbar lane, see text_max) */
    SDL_Rect track;    /* the scrollbar lane (x, y and h of the track, w its width) */
    int      icon_x;   /* an icon's left edge */
    int      text_x;   /* a name's left edge */
    int      text_max; /* the room for a name: to the scrollbar lane */
    int      check_x;  /* the left edge of a marked row's check mark box (at the lane's left) */
    int      text_max_marked;  /* the room for a marked row's name: to its check mark */
} ExpPane;

typedef struct {
    int      w, h;                  /* the view, clamped */
    int      panes;                 /* 1 or 2 */
    ExpPane  pane[EXP_MAX_PANES];
    SDL_Rect divider;               /* between two panes (w 0 for one); draw it after the panes */
    SDL_Rect foot;                  /* the footer band */
    int      item_h;
    int      icon_size;             /* the icon's side: item_h less its padding, at least 8, never above item_h or a pane's width */
    int      whole_rows;            /* whole rows in the list (may be 0 in a very short list) */
    int      page_rows;             /* whole rows in the list, at least 1 */
    int      partial_px;            /* height of the partly shown row after them: list height % item_h */
} ExpLayout;

/* Lay the explorer out in a w by h view: one pane (single) or two side by side (the left
 * w / 2 wide).  The bands are cut to fit, in order: the footer, then the title band. */
void exp_layout_compute(int w, int h, bool single, const ExpMetrics *m, ExpLayout *out);

/* ---- Rows ---- */

/* How many rows to draw from the first one shown: the whole rows plus the partly shown
 * one if there is any of it.  (The list is clipped to its rectangle.) */
int exp_rows_to_draw(const ExpLayout *l);

/* Where the parts of row r (0 = the first shown) of pane slot are.  All inside the row's
 * rectangle (full list width, item_h high, from the list top) when it is inside the list. */
typedef struct {
    SDL_Rect row;      /* the whole row: the selection tint goes here */
    SDL_Rect bar;      /* the selection's accent bar, at the left edge */
    SDL_Rect icon;     /* the icon */
    SDL_Rect text;     /* the band the name is drawn in (x = text_x, w = the room for the name), the row's height */
    SDL_Rect check;    /* the check mark box of a marked row (empty for others) */
} ExpRow;

void exp_row_parts(const ExpLayout *l, const ExpMetrics *m, int slot, int r, bool marked, ExpRow *out);

/* The first row shown, given the selected row, the whole rows that fit (page) and the
 * previous first row.  The explorer's long-standing rule, exactly: scroll only as far
 * as needed to bring the selection into view; the result is never below 0 for sel >= 0
 * and is not clamped to the item count (the caller draws only the rows that exist). */
int exp_scroll_top(int sel, int page, int prev_top);

/* The scrollbar for a list of count rows with page whole rows visible from top.  Returns
 * false (nothing to draw) if everything fits.  The thumb is at least thumb_min tall, at
 * the top of the track for top 0 and at its bottom for the last possible top; track is
 * the lane of the pane, and the thumb lies inside it. */
bool exp_scrollbar(const SDL_Rect *track, int count, int page, int top, int thumb_min, SDL_Rect *thumb);

/* ---- Pane title ---- */

typedef struct {
    int title_x, title_w;   /* the folder name, ellipsised to title_w (not above its natural width) */
    int path_x, path_w;     /* the dim parent path beside it; path_w 0 and path_x -1 if hidden */
    SDL_Rect underline;     /* the active pane's underline under the title (if the renderer uses it) */
} ExpHeader;

/* The title band of a pane: the folder name first, the parent path in what is left if
 * that is at least m->min_path.  title_nat and path_nat are the natural text widths. */
void exp_header_layout(const ExpPane *pane, int title_nat, int path_nat, const ExpMetrics *m, ExpHeader *out);

/* ---- Footer ---- */

typedef struct {
    int  name_x, name_w;     /* the selected name, ellipsised to name_w */
    bool show_size, show_index, show_marked;
    int  size_x, index_x, marked_x;
    SDL_Rect check;          /* the check mark box of the marked item (inside the band) */
    int  count_x;            /* where the marked count's text starts */
} ExpFooter;

/* The footer: the name on the left; on the right the size, the index ("3 / 11") and, when
 * there are marked entries, the marked item (check mark and count), each at its natural
 * width, separated by m->gap.  If the name would keep less than m->min_name, the size is
 * dropped, then the index.  The marked item is shown whenever has_marked, whatever its
 * measured width (marked_nat includes the check mark, so it is never 0 in practice).  The
 * clipboard is not a footer item. */
void exp_footer_layout(const ExpLayout *l, int name_nat, int size_nat, int index_nat, bool has_marked,
                       int marked_nat, const ExpMetrics *m, ExpFooter *out);

/* ---- Row look ---- */

typedef enum {
    EXP_LOOK_TEXT,       /* an ordinary entry */
    EXP_LOOK_LINK,       /* a symlink */
    EXP_LOOK_SELECTED,   /* the selected row */
    EXP_LOOK_MARKED,     /* marked (drawn with a check mark) */
    EXP_LOOK_COPIED,     /* on the clipboard to be copied */
    EXP_LOOK_CUT         /* on the clipboard to be moved (the icon is dimmed too) */
} ExpLook;

/* The facts about a row, as flags */
#define EXP_ROW_CUT      1u
#define EXP_ROW_COPIED   2u
#define EXP_ROW_MARKED   4u
#define EXP_ROW_SELECTED 8u
#define EXP_ROW_LINK     16u

/* What decides how a row's name is drawn, by precedence: cut, copied, marked, selected,
 * link, text.  Whether the row is selected is separate (it also gets the fill and bar). */
ExpLook exp_row_look(unsigned flags);

/* The text colour of a look on the page or, if on_selected_row, on the selected fill. */
SDL_Color exp_look_colour(const FlatPalette *p, ExpLook look, bool on_selected_row);

#endif /* EXPLORER_LAYOUT_H */
