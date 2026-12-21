#ifndef UI_SHAPES_H
#define UI_SHAPES_H

#include <SDL2/SDL_rect.h>
#include <stdbool.h>

/* Rounded rectangles as lists of plain rectangles ("spans"), so a renderer can
 * draw them with SDL_RenderFillRects.  Pure integer geometry: no SDL calls, no
 * state, no allocation.
 *
 * A corner is a circle quarter sampled at pixel centres: a pixel belongs to the
 * shape if its centre lies within the circle.  The radius is clamped to
 * min(w, h) / 2 and to UI_ROUND_MAX_R.  Rows with the same indent are merged, so
 * the lists are short (about 2 * radius + 1 rectangles for a fill).  The
 * rectangles of one list never overlap, so they are safe to draw blended. */

#define UI_ROUND_MAX_R 128

/* Valid input: x, y, w and h within +-2^20 (so x + w cannot overflow), any
 * radius and thickness (clamped as described below).  Cost is linear in h. */

/* Upper bounds on the rectangle counts, for sizing out[] */
#define UI_ROUND_FILL_MAX     (2 * UI_ROUND_MAX_R + 1)
#define UI_ROUND_OUTLINE_MAX  (4 * UI_ROUND_MAX_R + 8)

/* Write the rectangles of the filled shape to out[0..cap) and return how many.
 * Returns 0 for an empty rect and -1 if cap is too small (out is then
 * unspecified). */
int ui_round_fill_spans(const SDL_Rect *r, int radius, SDL_Rect *out, int cap);

/* The same for a ring: the shape minus the same shape shrunk by thick on every
 * side (inner radius radius - thick, not below 0).  thick below 1 counts as 1; a
 * thickness that leaves no inner area gives the full fill. */
int ui_round_outline_spans(const SDL_Rect *r, int radius, int thick, SDL_Rect *out, int cap);

/* A chevron (an arrow head, ">" or "<") as rectangles, so the settings page needs
 * no arrow glyph from the user's font.  One rectangle per row of box, thick wide
 * strokes meeting at the apex on the right edge (point_right) or the left edge,
 * the arms reaching the opposite edge at the top and bottom rows.  The rows are
 * mirror-symmetric about the middle and each overlaps its neighbour, so the
 * shape is connected.  thick is clamped to 1..box width.  Returns the count
 * (box->h, at most UI_CHEVRON_MAX), 0 for an empty box, or -1 if cap is too
 * small or the box is taller than UI_CHEVRON_MAX. */
#define UI_CHEVRON_MAX 260
int ui_chevron_spans(const SDL_Rect *box, int thick, bool point_right, SDL_Rect *out, int cap);

/* A check mark as rectangles, so the explorer needs no glyph from the user's font: a
 * short stroke from the left edge down to a vertex near the bottom, and a long one from
 * the vertex up to the top right corner, each thick wide.  One rectangle per row and
 * stroke (the two merge near the vertex), none overlapping, all inside box; every row
 * of the box has at least one.  thick is clamped to 1..min(box w, box h).  Returns the
 * count (at most 2 * box->h, and UI_CHECK_MAX), 0 for an empty box, or -1 if cap is too
 * small or the box is taller than UI_CHECK_MAX / 2. */
#define UI_CHECK_MAX 512
int ui_check_spans(const SDL_Rect *box, int thick, SDL_Rect *out, int cap);

/* A filled arrow head (a triangle) as rectangles, for the key badges of the hint line (up/down
 * and left/right): one rectangle per row (up, down) or per column (left, right) of box, 1 px
 * thick, centred on the middle line, from a 1 px tip to the full width (or height) of box at
 * the base.  The rectangles do not overlap and are all inside box.  Returns the count (box
 * h for up and down, box w for left and right), 0 for an empty box, or -1 if cap is too
 * small or the box is longer than UI_ARROW_MAX in the direction of the arrow. */
typedef enum { UI_ARROW_UP, UI_ARROW_DOWN, UI_ARROW_LEFT, UI_ARROW_RIGHT } UiArrowDir;
#define UI_ARROW_MAX 260
int ui_arrow_spans(const SDL_Rect *box, UiArrowDir dir, SDL_Rect *out, int cap);

#endif /* UI_SHAPES_H */
