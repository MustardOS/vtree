#ifndef FLAT_LAYOUT_H
#define FLAT_LAYOUT_H

#include <SDL2/SDL_rect.h>
#include <stdbool.h>
#include "ui_scale.h"

/* Geometry of the Flat modal boxes (the choice prompt, the menus, the chooser, message, info,
 * About, paste, Disk Info and viewer-menu dialogs), the toast and the progress bar.  Pure computation
 * (no SDL calls, no state, no allocation, integers only), so the host tests run it without
 * a display.  The drawing helpers in ui_draw.c measure the texts, ask this module where
 * everything goes, and draw.
 *
 * Inputs are clamped to 0..FLAT_DIM_MAX, so nothing overflows.  Every rectangle returned
 * lies inside the view, a modal's parts lie inside its box and above the footer, and the
 * parts do not overlap one another.  Settings keeps its own modal and toast geometry
 * (settings_layout.c).
 *
 * Limits: a view larger than FLAT_DIM_MAX in either direction is treated as FLAT_DIM_MAX
 * (so the returned rectangles lie inside that, not the real view), and a modal is never taller
 * than the room above the footer less two vertical margins.  A view so short that not even the
 * stripe, the border and one row fit gives a box cut at the bottom: the parts are placed from the
 * top and cut off, never overlapped or moved outside the box. */

#define FLAT_DIM_MAX 16384

/* The pixel metrics, from the screen scale and the heights of the fonts the pieces use.
 * A height of 0 or less (a font that did not open) stands in with the font's px. */
typedef struct {
    int stripe;        /* the accent stripe along a modal's top: len(3) */
    int edge;          /* a modal's border: len(1) */
    int pad_x;         /* from a modal's inner edge to its texts: len(16) */
    int pad_y;         /* above and below a body's lines: len(8) */
    int title_h;       /* the title band: FH(header) + len(12) */
    int icon;          /* a row's icon: len(32) */
    int icon_gap;      /* between an icon and its label: len(10) */
    int row_pitch;     /* a text row: FH(menu) + len(10) */
    int row_pitch_icon;/* a row with icons: max(row_pitch, icon + len(8)) */
    int line_h;        /* a body line: FH(menu) + len(6) */
    int hint_h;        /* the hint band: FH(footer) + len(10) */
    int bar_w;         /* a selected row's accent bar: len(3) */
    int chevron;       /* a row's chevron box (its side, and its width): len(10) */
    int margin;        /* from the screen's side edges to a modal or toast: len(16) */
    int vmargin;       /* above and below a modal: len(8) */
    int toast_h;       /* the toast: font px(menu) + len(16) */
    int toast_pad;     /* its text's side padding: len(12) */
    int toast_gap;     /* above the footer: len(8) */
} FlatMetrics;

void flat_metrics(const UiScale *ui, int fh_header, int fh_menu, int fh_footer, FlatMetrics *out);

/* ---- Modal ---- */

/* What a modal holds.  Its parts, top to bottom: the stripe, the title band, a body of
 * body_lines lines, rows rows, the hint band. */
typedef struct {
    int  view_w, view_h;     /* the view rendered */
    int  foot_h;             /* the footer's height: the box is centred above it */
    int  min_w;              /* the narrowest the box may be (before the screen limit) */
    int  content_w;          /* the widest natural content width (title, rows, ...), without padding */
    bool has_title, has_hint, has_icons;
    int  body_lines;         /* lines of body text (0 = none) */
    int  rows;               /* list rows (0 = none) */
    int  sel;                /* the selected row; clamped into 0..rows-1 */
    int  title_h;            /* 0: the metrics' title band; else its height (a title with a logo) */
    int  hint_w;             /* the natural width of the hint line (0: not given): the box is made wide enough for
                              * it (as for content_w), up to the screen limit, so the hint is not clipped */
    bool protect_hint;       /* the hint must stay (a confirmation): when too tall, the title goes first,
                              * then the rows (down to none) and the body lines (down to none), never the hint */
} FlatModalSpec;

typedef struct {
    SDL_Rect box;            /* the whole modal; its border is drawn inside, metrics.edge thick */
    SDL_Rect stripe;         /* along the top, full width */
    SDL_Rect title;          /* the title's text band (inside the padding); empty if none */
    SDL_Rect body;           /* the body's text lines, body_lines_shown of them, line_h apart; empty if none */
    SDL_Rect list;           /* the visible rows, full inner width: shown_rows of them, row_pitch apart */
    SDL_Rect hint;           /* the hint's text band; empty if none or dropped for lack of room */
    int text_x, text_w;      /* where texts start and how wide they may be (inside the padding) */
    int row_pitch;
    int total_rows, first_row, shown_rows;   /* the window: rows first_row .. first_row + shown_rows - 1 */
    int body_lines_shown;
    bool more_above, more_below;             /* rows exist outside the window */
} FlatModal;

/* Lay a modal out.  Width: clamp(max(min_w, content_w + 2 * pad_x + 2 * edge), 1, view_w - 2 * margin),
 * centred; the height follows the content, centred in the view above the footer, at most the
 * space above the footer less the vertical margins.  When that is too little: the rows are
 * windowed around sel (at least one stays), then the body loses lines, then the hint is
 * dropped, then the title, and in the end the parts are cut from the bottom.  The selected
 * row is always in the window. */
void flat_modal_layout(const FlatMetrics *m, const FlatModalSpec *spec, FlatModal *out);

/* Row i (0 = the first shown) of the window, full inner width; false if i is outside it
 * (or the row has no room left). */
bool flat_modal_row(const FlatModal *mod, int i, SDL_Rect *row);

/* The parts of a window row: the row, the selection bar at its left, the icon (if the
 * list has icons), the label band and the chevron (if the row has one) at its right end.
 * All inside the row; the label band does not overlap the icon or chevron. */
typedef struct {
    SDL_Rect row, bar, icon, label, chevron;
} FlatRowParts;

void flat_row_parts(const FlatMetrics *m, const SDL_Rect *row, bool icons, bool chevron, FlatRowParts *out);

/* ---- Toast ---- */

typedef struct {
    SDL_Rect box, bar, text;   /* text: the band the message is drawn in (cut to its width) */
    bool     ellipsis;         /* the message is wider than text.w */
} FlatToast;

/* A toast just above the footer, centred, as wide as its text needs (text_nat) with its
 * padding and accent bar but at most the view less its margins and keep_clear at each
 * side (room for something floating at a corner). */
void flat_toast_layout(const FlatMetrics *m, int view_w, int view_h, int foot_h, int text_nat, int keep_clear, FlatToast *out);

/* ---- Progress ---- */

/* The filled part of a progress track: done of total, clamped (done below 0 is 0, above
 * total is total); total of 0 or less is empty.  64-bit safe: no overflow for any values. */
void flat_progress_rects(const SDL_Rect *track, long long done, long long total, SDL_Rect *fill);

#endif /* FLAT_LAYOUT_H */
