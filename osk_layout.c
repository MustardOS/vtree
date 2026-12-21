// osk_layout.c — on-screen keyboard geometry and palette (pure computation)
#include "osk_layout.h"
#include "ui_colour.h"
#include <string.h>

#define KW_MIN   16
#define DIM_MAX  16384

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Everything that follows from the key pitch, with the box height for the keys
// shown (box_h_shown) and hidden (box_h_hidden).  Integer arithmetic, half-up.
typedef struct {
    int pad, gap, pop;
    int key_px, key_sel_px, field_px, title_px;
    int title_h, field_h;
    int box_w, box_h_shown, box_h_hidden;
} Metrics;

static void metrics(int kw, Metrics *m) {
    m->pad        = imax(4, (15 * kw + 50) / 100);
    m->gap        = imax(3, kw / 12);
    m->pop        = imax(2, kw / 16);
    // Font sizes are capped (OSK_FONT_PX_MAX) so that a very large screen
    // cannot ask the font library for an absurd size
    m->key_px     = imin(imax(8, (45 * kw + 50) / 100), OSK_FONT_PX_MAX - 12);
    m->key_sel_px = imin(imax(m->key_px + 1, (11 * m->key_px + 5) / 10), OSK_FONT_PX_MAX);
    m->field_px   = imin(imax(8, (42 * kw + 50) / 100), OSK_FONT_PX_MAX);
    m->title_px   = imin(imax(12, (3 * kw + 5) / 10), OSK_FONT_PX_MAX);
    m->title_h    = imax((4 * kw + 5) / 10, (13 * m->title_px + 9) / 10);
    m->field_h    = imax((8 * kw + 5) / 10, (13 * m->field_px + 9) / 10 + 2);
    m->box_w      = 10 * kw + 2 * m->pad;
    m->box_h_shown  = 4 * m->pad + m->title_h + m->field_h + 5 * kw;
    m->box_h_hidden = 3 * m->pad + m->title_h + m->field_h;
}

void osk_layout_compute(int screen_w, int screen_h, int footer_h, bool keys_shown, OskLayout *out) {
    int W = clampi(screen_w, 0, DIM_MAX);
    int H = clampi(screen_h, 0, DIM_MAX);
    int F = clampi(footer_h, 0, DIM_MAX);
    int avail_w = W - 4, avail_h = H - F - 4;

    int kw = imax(imin(84 * W / 1000, 78 * H / 680), KW_MIN);
    Metrics m;
    metrics(kw, &m);
    while (kw > KW_MIN && (m.box_w > avail_w || m.box_h_shown > avail_h)) {
        kw--;
        metrics(kw, &m);
    }

    OskLayout *o = out;
    o->kw = kw;
    o->pad = m.pad; o->gap = m.gap; o->pop = m.pop;
    o->title_h = m.title_h; o->field_h = m.field_h;
    o->key_px = m.key_px; o->key_sel_px = m.key_sel_px;
    o->field_px = m.field_px; o->title_px = m.title_px;
    o->box_radius  = m.pad;
    o->tab_radius  = m.title_h / 4;
    o->tab_border  = imax(2, m.title_h / 12);
    o->caret_thick = imax(2, m.field_h / 14);
    o->keys_shown  = keys_shown;
    o->fits = m.box_w <= avail_w && m.box_h_shown <= avail_h;

    int box_h = keys_shown ? m.box_h_shown : m.box_h_hidden;
    o->box.w = m.box_w;
    o->box.h = box_h;
    o->box.x = (W - m.box_w) / 2;
    o->box.y = imax(0, H - F - 2 - box_h);

    int inner_w = 10 * kw;
    o->title_row.x = o->box.x + m.pad;
    o->title_row.y = o->box.y + m.pad;
    o->title_row.w = inner_w;
    o->title_row.h = m.title_h;
    o->field.x = o->title_row.x;
    o->field.y = o->title_row.y + m.title_h + m.pad;
    o->field.w = inner_w;
    o->field.h = m.field_h;
    o->grid.x = o->field.x;
    o->grid.y = o->field.y + m.field_h + m.pad;
    o->grid.w = keys_shown ? inner_w : 0;
    o->grid.h = keys_shown ? 5 * kw : 0;
}

// Column edges of the action row, in cells
static const int act_edge[OSK_ACT_COLS + 1] = { 0, 2, 8, 10 };

SDL_Rect osk_layout_cap(const OskLayout *l, int row, int col) {
    SDL_Rect r = { 0, 0, 0, 0 };
    if (row < 0 || row > OSK_CHAR_ROWS) return r;
    int cells_x, cells_w;
    if (row == OSK_CHAR_ROWS) {
        if (col < 0 || col >= OSK_ACT_COLS) return r;
        cells_x = act_edge[col];
        cells_w = act_edge[col + 1] - act_edge[col];
    } else {
        if (col < 0 || col >= OSK_COLS) return r;
        cells_x = col;
        cells_w = 1;
    }
    r.x = l->grid.x + cells_x * l->kw + l->gap / 2;
    r.y = l->grid.y + row * l->kw + l->gap / 2;
    r.w = cells_w * l->kw - l->gap;
    r.h = l->kw - l->gap;
    return r;
}

SDL_Rect osk_layout_sel(const OskLayout *l, int row, int col) {
    SDL_Rect r = osk_layout_cap(l, row, col);
    if (r.w <= 0) return r;
    r.x -= l->pop; r.y -= l->pop;
    r.w += 2 * l->pop; r.h += 2 * l->pop;
    return r;
}

int osk_layout_cap_radius(const SDL_Rect *cap) {
    return imin(imax(4, cap->w / 8), cap->h / 2);
}

// ---------------------------------------------------------------------------
// Title row
// ---------------------------------------------------------------------------
void osk_title_fit(const SDL_Rect *row, int title_h, int title_w, const int tab_text_w[],
                   int badge_text_w, int current_tab, OskTitleFit *o) {
    memset(o, 0, sizeof(*o));
    if (current_tab < 0 || current_tab >= OSK_LAYER_COUNT) current_tab = 0;
    // Widths come from a font measurer; keep them in a sane range
    const int wmax = 65535;
    title_w = clampi(title_w, 0, wmax);
    title_h = clampi(title_h, 0, wmax);
    int gap = title_h / 3, extra = title_h / 2;
    int bw = clampi(badge_text_w, 0, wmax) + extra;
    int tw[OSK_LAYER_COUNT];
    for (int i = 0; i < OSK_LAYER_COUNT; i++) tw[i] = clampi(tab_text_w[i], 0, wmax) + extra;

    // The badge and the current tab are never dropped; if they alone are too
    // wide they share what is left in proportion to their widths (at least 1 px
    // each, so a row under 2 px cannot hold them)
    int used = bw + gap + tw[current_tab];
    if (used > row->w) {
        gap = imin(gap, imax(0, row->w - 2));
        int budget = imax(2, row->w - gap);
        int both = bw + tw[current_tab];                     // > 0: both include extra or the squeeze is moot
        int nb = both > 0 ? (int)((long long)budget * bw / both) : budget / 2;
        bw = imin(imax(1, nb), budget - 1);
        tw[current_tab] = budget - bw;
        used = bw + gap + tw[current_tab];
    }

    // The other tabs, nearest the current one first (lower index first at equal
    // distance), until one does not fit: a farther one is never shown instead
    o->tab_shown[current_tab] = true;
    bool full = false;
    for (int d = 1; d < OSK_LAYER_COUNT && !full; d++) {
        for (int s = -1; s <= 1 && !full; s += 2) {
            int i = current_tab + s * d;
            if (i < 0 || i >= OSK_LAYER_COUNT) continue;
            if (used + gap + tw[i] <= row->w) { o->tab_shown[i] = true; used += gap + tw[i]; }
            else full = true;
        }
    }

    // Place from the right edge inwards
    int x = row->x + row->w;
    for (int i = OSK_LAYER_COUNT - 1; i >= 0; i--) {
        if (!o->tab_shown[i]) continue;
        x -= tw[i];
        o->tab[i].x = x; o->tab[i].y = row->y; o->tab[i].w = tw[i]; o->tab[i].h = title_h;
        x -= gap;
    }
    x -= bw;
    o->badge.x = x; o->badge.y = row->y; o->badge.w = bw; o->badge.h = title_h;

    // What is left is the title's
    int avail = x - gap - row->x;
    o->title.x = row->x; o->title.y = row->y; o->title.h = title_h; o->title.w = 0;
    if (title_w > 0 && avail > 0) {
        if (title_w <= avail)        o->title.w = title_w;
        else if (avail >= title_h) { o->title.w = avail; o->title_clipped = true; }
    }
}

// ---------------------------------------------------------------------------
// Palette (the colour arithmetic is in ui_colour.c)
// ---------------------------------------------------------------------------
void osk_palette(const Theme *t, bool insert_mode, OskPalette *o) {
    SDL_Color bg = ui_opaque(t->menu_bg);
    o->box_fill = t->menu_bg;
    o->box_edge = ui_opaque(t->menu_border);
    o->cap       = ui_mix(bg, t->text, 12);
    o->cap_space = ui_mix(bg, t->text, 7);
    o->label     = ui_opaque(t->text);
    o->dim_label = ui_dim_on(o->cap, t->text_disabled, t->text);
    o->dim_text  = ui_dim_on(bg, t->text_disabled, t->text);
    o->sel_fill    = ui_opaque(t->highlight_bg);
    o->sel_label   = ui_opaque(t->highlight_text);
    o->sel_outline = ui_better_of(t->highlight_text, t->text, bg);
    o->tab_outline = ui_opaque(theme_accent(t));       // the accent: the theme's Accent key, else LinkText
    o->badge_filled = !insert_mode;
    if (insert_mode) {
        o->badge_fill    = bg;
        o->badge_outline = o->dim_text;
        o->badge_label   = o->dim_text;
    } else {
        o->badge_fill    = ui_opaque(t->marked);
        o->badge_outline = o->badge_fill;
        o->badge_label   = ui_better_of(t->menu_bg, t->text, o->badge_fill);
    }
    o->field_fill = ui_opaque(t->alt_bg);
    o->field_edge = ui_opaque(t->menu_border);
    o->field_text = ui_opaque(t->text);
}
