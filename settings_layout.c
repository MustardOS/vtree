// settings_layout.c — settings page geometry, item list, scrolling and palette
// (pure computation; see settings_layout.h)
#include "settings_layout.h"
#include "flat_palette.h"
#include "ui_colour.h"

#define DIM_MAX SET_DIM_MAX
#define WIDTH_MAX 65535

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---------------------------------------------------------------------------
// Sizes
// ---------------------------------------------------------------------------
// The smaller font for badge text: 72% of a size
static int small_of(int px) { return ui_small_px(px); }          // the app-wide small font rule

// The height of a font when the caller did not measure it (as the bundled font measures)
static int estimate_h(int px) { return (4 * px + 2) / 3; }

// What follows from the screen alone (u): margins, gaps, the scrollbar lane, the
// value column.  Nothing here depends on the font settings.
static void screen_metrics(int W, int u, SettingsLayout *o) {
    o->u = u;
    o->row_gap  = imax(1, u / 36);
    o->margin   = imax(4, (4 * u + 5) / 10);
    o->text_x   = o->margin + imax(2, u / 6);
    o->bar_w    = imax(3, u / 8);
    o->gap      = imax(4, u / 3);
    o->scroll_w   = imax(2, u / 12);
    o->scroll_pad = imax(2, u / 18);
    o->scroll_x   = W - o->scroll_w - o->scroll_pad;
    o->fill_r     = o->scroll_x - imax(2, u / 12);
    o->value_r    = W - o->margin - imax(4, u / 3);
    o->rule_thick = imax(1, u / 36);
    o->chev_gap = imax(3, u / 9);
    o->sw_gap   = imax(2, u / 18);
}

// What follows from the three heights: row_h (List), head_u (Header), menu_u (Menu),
// with the font sizes they were made for.
static void unit_metrics(int W, int H, int F, int u, int row_h, int head_u, int menu_u, int head_h,
                         int list_px, int header_px, int menu_px, SettingsLayout *o) {
    o->row_h = row_h; o->head_u = head_u; o->menu_u = menu_u;
    o->row_px = list_px;     o->row_small_px = small_of(list_px);
    o->title_px = header_px; o->head_small_px = small_of(header_px);
    o->menu_px = menu_px;    o->menu_small_px = small_of(menu_px);
    o->head_h = head_h;
    o->underline_thick = imax(2, menu_u / 12);

    o->title.x = 0; o->title.y = 0;      o->title.w = W; o->title.h = head_u;
    o->tabs.x = 0;  o->tabs.y = head_u;  o->tabs.w = W;  o->tabs.h = menu_u;
    o->sep_y = head_u + menu_u - o->rule_thick;
    o->list.x = 0;
    o->list.y = head_u + menu_u + imax(2, u / 5);
    o->list.w = W;
    o->list.h = imax(0, H - F - o->list.y);

    o->toggle_h = (22 * row_h + 18) / 36;
    o->toggle_w = 2 * o->toggle_h;
    o->knob_pad = imax(2, o->toggle_h / 7);
    o->badge_h   = (3 * o->row_small_px + 1) / 2;
    o->badge_pad = imax(3, 6 * o->row_small_px / 10);
    o->badge_r   = imax(2, o->badge_h / 4);
    o->tab_badge_h   = (3 * o->menu_small_px + 1) / 2;
    o->tab_badge_pad = imax(3, 6 * o->menu_small_px / 10);
    o->tab_badge_r   = imax(2, o->tab_badge_h / 4);
    o->chev_h      = (2 * o->row_px + 2) / 3;
    o->chev_w      = imax(3, o->chev_h / 2);
    o->chev_stroke = imax(2, o->row_px / 9);
    o->swatch_w = (11 * o->row_px + 9) / 18;
    o->swatch_h = (14 * o->row_px + 9) / 18;
    o->action_h      = (5 * row_h + 3) / 6;
    o->action_r      = imax(3, 2 * row_h / 9);
    o->action_border = imax(2, row_h / 18);
}

// The padding for a share k (0..1000) of the full padding
static int pad_at(int pad_full, int k) {
    return SET_PAD_MIN + ((pad_full - SET_PAD_MIN) * k + 500) / 1000;
}

void settings_layout_compute(int screen_w, int screen_h, int footer_h, int pad_full, const SettingsFonts *fonts,
                             SettingsLayout *o) {
    const int W = clampi(screen_w, 0, DIM_MAX), H = clampi(screen_h, 0, DIM_MAX), F = clampi(footer_h, 0, DIM_MAX);
    o->w = W; o->h = H; o->footer_h = F;
    pad_full = clampi(pad_full, SET_PAD_MIN, SET_U_MAX);

    // The font sizes, exactly as given; a height not measured is estimated
    const int lpx = clampi(fonts->list_px,   1, SET_FONT_PX_MAX);
    const int hpx = clampi(fonts->header_px, 1, SET_FONT_PX_MAX);
    const int mpx = clampi(fonts->menu_px,   1, SET_FONT_PX_MAX);
    const int lfh = fonts->list_h   > 0 ? clampi(fonts->list_h,   1, DIM_MAX) : estimate_h(lpx);
    const int hfh = fonts->header_h > 0 ? clampi(fonts->header_h, 1, DIM_MAX) : estimate_h(hpx);
    const int mfh = fonts->menu_h   > 0 ? clampi(fonts->menu_h,   1, DIM_MAX) : estimate_h(mpx);
    const int sfh = fonts->head_small_h > 0 ? clampi(fonts->head_small_h, 1, DIM_MAX) : estimate_h(small_of(hpx));

    // The screen unit: margins, gaps and the like; no shrinking, no font involved
    const int u = clampi(imin(3 * H / 40, 9 * W / 160), SET_U_MIN, SET_U_MAX);
    screen_metrics(W, u, o);

    // The largest share k of the full padding for which the list holds a heading and 3 whole rows
    #define LAYOUT_AT(kk) (unit_metrics(W, H, F, u, lfh + pad_at(pad_full, kk), hfh + pad_at(pad_full, kk), \
                                        mfh + pad_at(pad_full, kk), sfh + pad_at(pad_full, kk), lpx, hpx, mpx, o), \
                           o->list.h >= o->head_h + SET_MIN_VISIBLE_ROWS * o->row_h)
    int k = 1000;
    bool fits = true;
    if (!LAYOUT_AT(1000)) {
        if (!LAYOUT_AT(0)) {
            k = 0;
            fits = false;
        } else {
            int lo = 0, hi = 1000;                                   // lo fits, hi does not
            while (hi - lo > 1) {
                int mid = (lo + hi) / 2;
                if (LAYOUT_AT(mid)) lo = mid; else hi = mid;
            }
            k = lo;
        }
    }
    (void)LAYOUT_AT(k);                                                 // leave the layout of the chosen k in o
    #undef LAYOUT_AT
    o->k = k;
    o->pad = pad_at(pad_full, k);
    o->fits = fits;
}

// ---------------------------------------------------------------------------
// Tabs
// ---------------------------------------------------------------------------
void settings_tabs_fit(const SettingsLayout *l, int l1_text_w, int r1_text_w, const int label_w[SET_TABS],
                       SettingsTabsFit *o) {
    const int by = l->tabs.y + (l->tabs.h - l->tab_badge_h) / 2;
    o->l1.w = clampi(l1_text_w, 0, WIDTH_MAX) + 2 * l->tab_badge_pad;
    o->r1.w = clampi(r1_text_w, 0, WIDTH_MAX) + 2 * l->tab_badge_pad;
    o->l1.h = o->r1.h = l->tab_badge_h;
    o->l1.y = o->r1.y = by;
    o->l1.x = l->margin;
    o->r1.x = l->w - l->margin - o->r1.w;

    const int mid_x = o->l1.x + o->l1.w + l->gap;
    const int mid_w = imax(3, o->r1.x - l->gap - mid_x);
    const int slot_w = mid_w / SET_TABS;
    const int inset = (7 * l->u + 9) / 18;
    for (int i = 0; i < SET_TABS; i++) {
        int lw = clampi(label_w[i], 0, WIDTH_MAX);
        SDL_Rect s = { mid_x + i * slot_w, l->tabs.y, i == SET_TABS - 1 ? mid_w - 2 * slot_w : slot_w, l->tabs.h };
        o->slot[i] = s;
        int w = imin(lw, s.w);
        o->label[i].x = s.x + (s.w - w) / 2;
        o->label[i].y = s.y;
        o->label[i].w = w;
        o->label[i].h = l->tabs.h - l->underline_thick;
        int uw = s.w - 2 * inset, ux = s.x + inset;
        if (uw < lw) { uw = imin(lw, s.w); ux = s.x + (s.w - uw) / 2; }
        o->underline[i].x = ux;
        o->underline[i].y = l->tabs.y + l->tabs.h - l->underline_thick;
        o->underline[i].w = uw;
        o->underline[i].h = l->underline_thick;
    }
}

// ---------------------------------------------------------------------------
// Items and scrolling
// ---------------------------------------------------------------------------
int settings_items_build(const int *group_first_row, int ngroups, int nrows, SettingsItem *out, int cap) {
    if (ngroups < 1 || nrows < 3) return -1;
    if (group_first_row[0] != 0) return -1;
    for (int g = 1; g < ngroups; g++)
        if (group_first_row[g] <= group_first_row[g - 1]) return -1;
    if (group_first_row[ngroups - 1] >= nrows - 2) return -1;

    int n = 0, g = 0;
    for (int r = 0; r < nrows; r++) {
        if (g < ngroups && group_first_row[g] == r) {
            if (n >= cap) return -1;
            out[n].heading = true; out[n].index = g; n++;
            g++;
        }
        if (n >= cap) return -1;
        out[n].heading = false; out[n].index = r; n++;
    }
    return n;
}

int settings_item_h(const SettingsLayout *l, const SettingsItem *it) {
    return it->heading ? l->head_h : l->row_h;
}

int settings_item_of_row(const SettingsItem *items, int n, int row) {
    for (int i = 0; i < n; i++)
        if (!items[i].heading && items[i].index == row) return i;
    return -1;
}

// Height of items [from, to)
static int span_h(const SettingsLayout *l, const SettingsItem *items, int from, int to) {
    int h = 0;
    for (int i = from; i < to; i++) h += settings_item_h(l, &items[i]);
    return h;
}

int settings_scroll(const SettingsLayout *l, const SettingsItem *items, int n, int sel, int prev_top) {
    if (n <= 0) return 0;
    const int list_h = l->list.h;
    sel = clampi(sel, 0, n - 1);
    int top = clampi(prev_top, 0, n - 1);

    if (sel < top) top = sel;
    while (top < sel && span_h(l, items, top, sel + 1) > list_h) top++;

    // No blank space at the end while items above would fit in it
    while (top > 0 && span_h(l, items, top - 1, n) <= list_h) top--;

    // Show the heading with the first row of its group when it fits.  After the
    // step above, so that the result is stable: asking again with the same
    // selection and this top changes nothing.
    if (top > 0 && items[top - 1].heading && span_h(l, items, top - 1, sel + 1) <= list_h) top--;
    return top;
}

int settings_visible_end(const SettingsLayout *l, const SettingsItem *items, int n, int top) {
    top = clampi(top, 0, n);
    int end = top, used = 0;
    while (end < n) {
        int h = settings_item_h(l, &items[end]);
        if (used + h > l->list.h) break;
        used += h;
        end++;
    }
    if (end > top && end < n && items[end - 1].heading) end--;      // no orphan heading
    return end;
}

bool settings_scrollbar(const SettingsLayout *l, const SettingsItem *items, int n, int top,
                        SDL_Rect *track, SDL_Rect *thumb) {
    const int total = span_h(l, items, 0, n);
    if (n <= 0 || total <= l->list.h) return false;
    track->x = l->scroll_x; track->y = l->list.y; track->w = l->scroll_w; track->h = l->list.h;

    long long th = (long long)l->list.h * l->list.h / total;
    int thumb_h = (int)th;
    if (thumb_h < l->row_h / 2) thumb_h = l->row_h / 2;
    if (thumb_h > l->list.h) thumb_h = l->list.h;

    int last_top = settings_scroll(l, items, n, n - 1, n - 1);
    top = clampi(top, 0, last_top);
    int above = span_h(l, items, 0, top), above_max = span_h(l, items, 0, last_top);
    int travel = l->list.h - thumb_h;
    int off = above_max > 0 ? (int)((long long)travel * above / above_max) : 0;
    thumb->x = l->scroll_x; thumb->w = l->scroll_w;
    thumb->y = l->list.y + off;
    thumb->h = thumb_h;
    return true;
}

// ---------------------------------------------------------------------------
// Row split
// ---------------------------------------------------------------------------
// The widest part of a row's right-hand block that is not the value text
static int fixed_block_w(const SettingsLayout *l, SettingsKind kind) {
    switch (kind) {
    case SET_KIND_VALUE:   return 2 * (l->chev_w + l->chev_gap);
    case SET_KIND_PRESET:  return 2 * (l->chev_w + l->chev_gap) + l->chev_gap + 5 * l->swatch_w + 4 * l->sw_gap;
    case SET_KIND_KEYBIND: return 2 * l->badge_pad;
    default:               return 0;
    }
}

int settings_value_cap(const SettingsLayout *l, SettingsKind kind) {
    const int inner = imax(0, l->value_r - l->text_x);
    int cap;
    switch (kind) {
    case SET_KIND_KEYBIND: cap = imax(0, inner * 40 / 100 - 2 * l->badge_pad); break;
    case SET_KIND_TOGGLE:
    case SET_KIND_ACTION:  return 0;
    default:               cap = inner * 55 / 100; break;
    }
    // A label floor: growing chevrons, swatches and badges (large List sizes) must
    // not squeeze the label out, so the value gives way first
    return imax(0, imin(cap, inner - fixed_block_w(l, kind) - l->gap - inner * 25 / 100));
}

void settings_row_split(const SettingsLayout *l, SettingsKind kind, int value_w, SettingsRowSplit *o) {
    const int inner = imax(0, l->value_r - l->text_x);
    const int chev_gap = l->chev_gap, sw_gap = l->sw_gap;
    value_w = clampi(value_w, 0, WIDTH_MAX);

    o->value_x = o->value_w = -1;
    o->chev_left_x = o->chev_right_x = o->swatch_x = -1;
    o->badge_x = o->badge_w = o->toggle_x = -1;

    int right = l->value_r;                    // the block grows leftwards from here
    switch (kind) {
    case SET_KIND_ACTION:
        o->block_x = right; o->block_w = 0;
        o->label_max = inner;
        return;
    case SET_KIND_TOGGLE:
        o->toggle_x = right - l->toggle_w;
        o->block_x = o->toggle_x;
        break;
    case SET_KIND_KEYBIND: {
        int vw = imin(value_w, settings_value_cap(l, kind));
        o->badge_w = vw + 2 * l->badge_pad;
        o->badge_x = right - o->badge_w;
        o->value_w = vw;
        o->value_x = o->badge_x + l->badge_pad;
        o->block_x = o->badge_x;
        break;
    }
    case SET_KIND_PATH:
        o->value_w = imin(value_w, settings_value_cap(l, kind));
        o->value_x = right - o->value_w;
        o->block_x = o->value_x;
        break;
    case SET_KIND_PRESET:
    case SET_KIND_VALUE:
        o->value_w = imin(value_w, settings_value_cap(l, kind));
        o->chev_right_x = right - l->chev_w;
        o->value_x = o->chev_right_x - chev_gap - o->value_w;
        o->chev_left_x = o->value_x - chev_gap - l->chev_w;
        o->block_x = o->chev_left_x;
        if (kind == SET_KIND_PRESET) {         // the colour swatches go left of the name
            o->swatch_x = o->chev_left_x - chev_gap - (5 * l->swatch_w + 4 * sw_gap);
            o->block_x = o->swatch_x;
        }
        break;
    }
    o->block_w = l->value_r - o->block_x;
    o->label_max = imax(0, o->block_x - l->gap - l->text_x);
}

// ---------------------------------------------------------------------------
// Prompt and toast
// ---------------------------------------------------------------------------
void settings_modal_layout(const SettingsLayout *l, int prompt_w_row, int prompt_w_small, SettingsModal *o) {
    const int pad_x = (2 * l->menu_u + 1) / 3;
    const int stripe = imax(2, l->u / 12);
    const int prompt_h = (3 * l->menu_u + 1) / 2;
    const int pitch = (11 * l->menu_u + 4) / 9;
    const int max_w = imax(1, l->w - 2 * l->margin);
    prompt_w_row = clampi(prompt_w_row, 0, WIDTH_MAX);
    prompt_w_small = clampi(prompt_w_small, 0, WIDTH_MAX);

    int want;
    o->prompt_small = false;
    o->prompt_ellipsis = false;
    if (prompt_w_row + 2 * pad_x <= max_w) {
        want = prompt_w_row + 2 * pad_x;
    } else {
        o->prompt_small = true;
        want = prompt_w_small + 2 * pad_x;
        if (want > max_w) o->prompt_ellipsis = true;
    }
    int w = imin(imax(want, 10 * l->menu_u), max_w);
    int h = stripe + prompt_h + 2 * pitch;
    o->box.w = w; o->box.h = h;
    o->box.x = (l->w - w) / 2;
    o->box.y = imax(0, (l->h - l->footer_h - h) / 2);
    o->stripe.x = o->box.x; o->stripe.y = o->box.y; o->stripe.w = w; o->stripe.h = stripe;
    o->prompt.x = o->box.x + pad_x; o->prompt.y = o->box.y + stripe;
    o->prompt.w = imax(0, w - 2 * pad_x); o->prompt.h = prompt_h;
    for (int i = 0; i < 2; i++) {
        o->option[i].x = o->box.x; o->option[i].w = w; o->option[i].h = pitch;
        o->option[i].y = o->box.y + stripe + prompt_h + i * pitch;
    }
}

void settings_toast_layout(const SettingsLayout *l, int text_w, SettingsToast *o) {
    const int pad_x = (2 * l->menu_u + 1) / 3;
    const int max_w = imax(1, l->w - 2 * l->margin);
    text_w = clampi(text_w, 0, WIDTH_MAX);
    int w = imin(text_w + 2 * pad_x + l->bar_w, max_w);
    o->box.w = w; o->box.h = l->menu_u;
    o->box.x = (l->w - w) / 2;
    o->box.y = imax(0, l->h - l->footer_h - l->menu_u - l->margin);
    o->bar.x = o->box.x; o->bar.y = o->box.y; o->bar.w = imin(l->bar_w, w); o->bar.h = l->menu_u;
    o->text.x = o->box.x + o->bar.w + pad_x;
    o->text.y = o->box.y;
    o->text.w = imax(0, w - o->bar.w - 2 * pad_x);
    o->text.h = l->menu_u;
    o->text_ellipsis = text_w > o->text.w;
}

// ---------------------------------------------------------------------------
// Palette
// ---------------------------------------------------------------------------
static SDL_Color readable(SDL_Color text, SDL_Color fill, double min) {
    return flat_readable(text, fill, min);
}

// The settings palette is the Flat palette (flat_palette.c) for everything they share,
// plus the colours only this page has (the toggles, the "press a button" text, the
// swatch edge).  The shared fields are exactly what this function made before the Flat
// palette existed; tests/flat_palette_test.c keeps a copy of that and compares.
void settings_palette(const Theme *t, SettingsPalette *o) {
    FlatPalette f;
    flat_palette(t, &f);
    const SDL_Color page = f.page;
    o->page = f.page;
    o->text = f.text;
    o->dim  = f.dim;
    o->rule = f.rule;
    o->accent = f.accent;

    o->sel_fill = f.sel_fill;
    o->sel_text = f.sel_text;
    o->sel_dim  = f.sel_dim;
    o->sel_accent = f.sel_accent;
    o->sel_accent_text = o->sel_accent;
    o->listen = ui_ensure_contrast(t->marked, o->sel_fill, 3.0, o->sel_text);

    o->track_off = ui_mix(page, o->text, 22);
    o->knob_off  = readable(ui_better_of(o->text, page, o->track_off), o->track_off, 1.8);
    o->track_on  = ui_ensure_contrast(o->accent, o->track_off, 1.5, o->text);
    o->knob_on   = readable(ui_better_of(o->text, page, o->track_on), o->track_on, 1.8);
    o->track_grey = ui_mix(page, o->text, 10);
    o->knob_grey  = ui_ensure_contrast(o->dim, o->track_grey, 1.8, o->text);
    o->sb_track = f.sb_track;
    o->sb_thumb = f.sb_thumb;
    o->swatch_edge = ui_mix(page, o->text, 40);

    o->modal_fill = f.modal_fill;
    o->modal_fill.a = t->menu_bg.a;                      // keeps MenuBg's alpha, as before
    o->modal_text = f.modal_text;
    o->modal_dim  = f.modal_dim;
    o->modal_edge = f.modal_edge;
    o->modal_stripe = f.modal_stripe;
    o->modal_sel_fill = f.modal_sel_fill;
    o->modal_sel_text = f.modal_sel_text;
    o->modal_sel_accent = f.modal_sel_accent;

    o->toast_fill = f.toast_fill;
    o->toast_edge = f.toast_edge;
    o->toast_bar  = f.toast_bar;
    o->toast_text = f.toast_text;
}
