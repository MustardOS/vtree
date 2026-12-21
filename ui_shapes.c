// ui_shapes.c — rounded rectangles as lists of plain rectangles
#include "ui_shapes.h"

// The radius actually used for a w by h rect: not below 0, not beyond half the
// short side, not beyond UI_ROUND_MAX_R.
static int clamp_radius(int w, int h, int radius) {
    int m = (w < h ? w : h) / 2;
    if (radius > m) radius = m;
    if (radius > UI_ROUND_MAX_R) radius = UI_ROUND_MAX_R;
    if (radius < 0) radius = 0;
    return radius;
}

// tab[i], for the first radius rows of a corner, is how many pixels the row is
// indented from the rect's side.  Pixel centres are tested in doubled
// coordinates so that everything stays integer: the circle's centre is at
// (radius, radius), a pixel's centre is a half step further in.
static void inset_table(int radius, int *tab) {
    const int limit = 4 * radius * radius;
    int j = radius;                      // the indent only shrinks as the rows go down
    for (int i = 0; i < radius; i++) {
        int dy = 2 * (radius - i) - 1;
        while (j > 0) {
            int dx = 2 * (radius - (j - 1)) - 1;
            if (dx * dx + dy * dy > limit) break;
            j--;
        }
        tab[i] = j;
    }
}

// Indent of row i of a rect of height h whose corners have the given table.
static int row_inset(int h, int radius, const int *tab, int i) {
    int d = i < h - 1 - i ? i : h - 1 - i;
    return d < radius ? tab[d] : 0;
}

int ui_round_fill_spans(const SDL_Rect *r, int radius, SDL_Rect *out, int cap) {
    if (r->w <= 0 || r->h <= 0) return 0;
    radius = clamp_radius(r->w, r->h, radius);
    int tab[UI_ROUND_MAX_R + 1];
    inset_table(radius, tab);

    int n = 0;
    int run_start = 0, run_inset = row_inset(r->h, radius, tab, 0);
    for (int i = 1; i <= r->h; i++) {
        int in = i < r->h ? row_inset(r->h, radius, tab, i) : -1;
        if (in == run_inset) continue;
        if (n >= cap) return -1;
        out[n].x = r->x + run_inset;
        out[n].y = r->y + run_start;
        out[n].w = r->w - 2 * run_inset;
        out[n].h = i - run_start;
        n++;
        run_start = i;
        run_inset = in;
    }
    return n;
}

// One row (or a run of identical rows) of an outline: the outer span and, if
// the row crosses the hole, the hole's span.
typedef struct { int ol, orr, il, ir; } RowSig;

static int emit_outline(const RowSig *s, int y, int h, SDL_Rect *out, int n, int cap) {
    if (s->il >= s->ir) {                        // no hole in these rows
        if (n >= cap) return -1;
        out[n].x = s->ol; out[n].y = y; out[n].w = s->orr - s->ol; out[n].h = h;
        return n + 1;
    }
    if (s->il > s->ol) {
        if (n >= cap) return -1;
        out[n].x = s->ol; out[n].y = y; out[n].w = s->il - s->ol; out[n].h = h;
        n++;
    }
    if (s->orr > s->ir) {
        if (n >= cap) return -1;
        out[n].x = s->ir; out[n].y = y; out[n].w = s->orr - s->ir; out[n].h = h;
        n++;
    }
    return n;
}

int ui_round_outline_spans(const SDL_Rect *r, int radius, int thick, SDL_Rect *out, int cap) {
    if (r->w <= 0 || r->h <= 0) return 0;
    if (thick < 1) thick = 1;
    if (thick > r->w) thick = r->w;       // at that size there is no hole anyway;
    if (thick > r->h) thick = r->h;       // keeps 2 * thick from overflowing
    radius = clamp_radius(r->w, r->h, radius);
    int tab[UI_ROUND_MAX_R + 1];
    inset_table(radius, tab);

    // The hole: the rect shrunk by thick, with the radius shrunk with it
    int hole_w = r->w - 2 * thick, hole_h = r->h - 2 * thick;
    int hole_r = 0, htab[UI_ROUND_MAX_R + 1];
    int has_hole = hole_w > 0 && hole_h > 0;
    if (has_hole) {
        hole_r = clamp_radius(hole_w, hole_h, radius - thick);
        inset_table(hole_r, htab);
    }

    int n = 0, run_start = 0;
    RowSig cur = {0, 0, 0, 0};
    for (int i = 0; i <= r->h; i++) {
        RowSig s = {0, 0, 0, 0};
        if (i < r->h) {
            int oi = row_inset(r->h, radius, tab, i);
            s.ol = r->x + oi;
            s.orr = r->x + r->w - oi;
            if (has_hole && i >= thick && i < r->h - thick) {
                int hi = row_inset(hole_h, hole_r, htab, i - thick);
                s.il = r->x + thick + hi;
                s.ir = r->x + r->w - thick - hi;
                if (s.il < s.ol) s.il = s.ol;      // keep the hole inside the outer span
                if (s.ir > s.orr) s.ir = s.orr;
            }
        }
        if (i > 0 && i < r->h && s.ol == cur.ol && s.orr == cur.orr &&
            s.il == cur.il && s.ir == cur.ir)
            continue;
        if (i > 0) {
            n = emit_outline(&cur, r->y + run_start, i - run_start, out, n, cap);
            if (n < 0) return -1;
        }
        cur = s;
        run_start = i;
    }
    return n;
}

int ui_chevron_spans(const SDL_Rect *box, int thick, bool point_right, SDL_Rect *out, int cap) {
    if (box->w <= 0 || box->h <= 0) return 0;
    if (box->h > UI_CHEVRON_MAX || box->h > cap) return -1;
    if (thick < 1) thick = 1;
    if (thick > box->w) thick = box->w;
    const int w = box->w, h = box->h, run = w - thick;      // how far a stroke's left edge travels
    // Width of a row: the stroke's thickness plus how far the stroke moves
    // between rows, so that neighbouring rows overlap
    const int step = h > 1 ? (2 * run + h - 2) / (h - 1) : 0;
    for (int i = 0; i < h; i++) {
        int d2 = i * 2 + 1 - h;                              // twice the distance from the middle
        if (d2 < 0) d2 = -d2;
        int sx = h > 1 ? ((h - 1 - d2) * run) / (h - 1) : run;
        int sw = thick + step;
        if (sw > w - sx) sw = w - sx;
        out[i].x = point_right ? box->x + sx : box->x + w - sx - sw;
        out[i].y = box->y + i;
        out[i].w = sw;
        out[i].h = 1;
    }
    return h;
}

int ui_check_spans(const SDL_Rect *box, int thick, SDL_Rect *out, int cap) {
    if (box->w <= 0 || box->h <= 0) return 0;
    if (box->h > UI_CHECK_MAX / 2 || cap < 2 * box->h) return -1;
    const int w = box->w > (1 << 20) ? (1 << 20) : box->w, h = box->h;     // (so w * 38 cannot overflow)
    const int t = thick < 1 ? 1 : thick > (w < h ? w : h) ? (w < h ? w : h) : thick;
    const int xv = ((w - t) * 38 + 50) / 100;                  // the left edge of the stroke at the vertex
    const int run = w - t - xv;                                // how far the long stroke travels sideways
    int ly0 = (h * 45 + 50) / 100;                             // the short stroke starts here
    if (ly0 > h - 1) ly0 = h - 1;
    const int lrows = h - 1 - ly0;
    int n = 0;
    for (int y = 0; y < h; y++) {
        // The long stroke: its left edge at this row and the next one (it moves left going down)
        const int r0 = h > 1 ? xv + run * (h - 1 - y) / (h - 1) : xv;
        const int r1 = (y < h - 1 && h > 1) ? xv + run * (h - 2 - y) / (h - 1) : r0;
        int rx = r1 < r0 ? r1 : r0, rend = (r1 < r0 ? r0 : r1) + t;
        int have_l = 0, lx = 0, lend = 0;
        if (y >= ly0) {                                        // the short stroke, moving right going down
            const int l0 = lrows > 0 ? xv * (y - ly0) / lrows : xv;
            const int l1 = (y < h - 1 && lrows > 0) ? xv * (y + 1 - ly0) / lrows : l0;
            lx = l0 < l1 ? l0 : l1;
            lend = (l0 < l1 ? l1 : l0) + t;
            have_l = 1;
        }
        if (have_l && lx < rend && rx < lend) {                // they meet: one rectangle
            if (lx < rx) rx = lx;
            if (lend > rend) rend = lend;
            have_l = 0;
        }
        if (have_l && lx < rx) {                               // short stroke first, left of the long one
            out[n++] = (SDL_Rect){ box->x + lx, box->y + y, lend - lx, 1 };
            have_l = 0;
        }
        out[n++] = (SDL_Rect){ box->x + rx, box->y + y, rend - rx, 1 };
        if (have_l) out[n++] = (SDL_Rect){ box->x + lx, box->y + y, lend - lx, 1 };
    }
    return n;
}

// A filled arrow head: the length of the arrow is the number of rows (up, down) or columns (left,
// right); the tip is one pixel across and the base the full width (or height) of the box
int ui_arrow_spans(const SDL_Rect *box, UiArrowDir dir, SDL_Rect *out, int cap) {
    if (box->w <= 0 || box->h <= 0) return 0;
    const bool vertical = (dir == UI_ARROW_UP || dir == UI_ARROW_DOWN);
    const int len = vertical ? box->h : box->w, base = vertical ? box->w : box->h;
    if (len > UI_ARROW_MAX || cap < len) return -1;
    for (int i = 0; i < len; i++) {
        // the width across at step i from the tip: 1 at the tip, base at the far end
        const int step = (dir == UI_ARROW_UP || dir == UI_ARROW_LEFT) ? i : len - 1 - i;
        const int across = len > 1 ? 1 + (int)((long long)(base - 1) * step / (len - 1)) : base;
        const int off = (base - across) / 2;
        if (vertical) out[i] = (SDL_Rect){ box->x + off, box->y + i, across, 1 };
        else          out[i] = (SDL_Rect){ box->x + i, box->y + off, 1, across };
    }
    return len;
}
