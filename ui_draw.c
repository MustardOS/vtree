// ui_draw.c — shared layout metrics and drawing helpers
#include "ui_draw.h"
#include "fileop.h"
#include "explorer_layout.h"
#include "fonts.h"
#include "hint_keys.h"
#include "render.h"
#include "ui_shapes.h"
#include <string.h>

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
int ui_len(const AppContext *ctx, int base) {
    return ui_scale_len(&ctx->render.ui, base);
}

void ui_frame_prepare(AppContext *ctx) {
    const UiScale *u = &ctx->render.ui;
    const int px[FONT_SMALL_COUNT] = {
        [FONT_SMALL_ROW]  = ui_small_px(u->font_px[UI_FONT_LIST]),
        [FONT_SMALL_HEAD] = ui_small_px(u->font_px[UI_FONT_HEADER]),
        [FONT_SMALL_MENU] = ui_small_px(u->font_px[UI_FONT_MENU]),
        [FONT_SMALL_FOOT] = ui_small_px(u->font_px[UI_FONT_FOOTER]),
    };
    fonts_small_ensure(ctx, px);
}

const FlatPalette *ui_flat_palette(AppContext *ctx) {
    FlatPaletteCache *c = &ctx->render.flat_cache;
    if (!c->valid || memcmp(&c->theme, &ctx->config.cfg.theme, sizeof(Theme)) != 0) {
        flat_palette(&ctx->config.cfg.theme, &c->pal);
        c->theme = ctx->config.cfg.theme;
        c->valid = true;
    }
    return &c->pal;
}

static int fit_measure(void *user, const char *s) {
    int w = 0;
    if (!user || TTF_SizeUTF8((TTF_Font *)user, s, &w, NULL) != 0) return -1;   // failed: not cached
    return w;
}

// One epoch number that moves when any of the font sets changes (the text-fit cache and the
// hint-line cache key on it)
static unsigned font_epoch(AppContext *ctx) {
    AppRender *r = &ctx->render;
    // The font generations are compared separately; the caches see one epoch number
    // that moves when any of them does
    // (the keyboard's fonts too: a handle address may be reused when they are reopened)
    const unsigned mg = fonts_main_generation(), sg = fonts_small_generation(), og = fonts_osk_generation();
    if (r->fit_main_gen != mg || r->fit_small_gen != sg || r->fit_osk_gen != og) {
        r->fit_main_gen = mg; r->fit_small_gen = sg; r->fit_osk_gen = og;
        r->fit_epoch++;
    }
    return r->fit_epoch;
}

int ui_fit_text(AppContext *ctx, TTF_Font *font, const char *src, int max_w, bool keep_end, char *out) {
    AppRender *r = &ctx->render;
    return text_fit_cached(&r->fit_cache, font, font_epoch(ctx), render_frame_count(),
                           src, max_w, keep_end, fit_measure, font, out);
}

// A bar for a font at px: the px plus the padding, but never less than the font's
// own height plus a little (0 height when the handle is not open)
static int bar_height(const AppContext *ctx, UiFontRole role, TTF_Font *font, int pad) {
    const int by_px = ctx->render.ui.font_px[role] + ui_len(ctx, pad);
    const int by_fh = (font ? TTF_FontHeight(font) : 0) + ui_len(ctx, 4);
    return SDL_max(by_px, by_fh);
}

int ui_header_bar_h(const AppContext *ctx) {
    return bar_height(ctx, UI_FONT_HEADER, ctx->render.font_header, 12);
}

int ui_footer_bar_h(const AppContext *ctx) {
    return bar_height(ctx, UI_FONT_FOOTER, ctx->render.font_footer, 16);
}

void ui_draw_border(AppContext *ctx, const SDL_Rect *r, int thick, SDL_Color c) {
    if (r->w <= 0 || r->h <= 0) return;
    if (thick < 1) thick = 1;
    if (thick > r->w / 2) thick = r->w / 2;
    if (thick > r->h / 2) thick = r->h / 2;
    SDL_Renderer *rend = ctx->render.renderer;
    SDL_SetRenderDrawColor(rend, c.r, c.g, c.b, c.a);
    if (thick < 1) {                               // 1 px wide or high: all of it is the border
        SDL_RenderFillRect(rend, r);
        return;
    }
    // Four strips, none overlapping (a blended colour would show an overlap twice)
    const SDL_Rect strips[4] = {
        { r->x, r->y, r->w, thick },                                        // top
        { r->x, r->y + r->h - thick, r->w, thick },                         // bottom
        { r->x, r->y + thick, thick, r->h - 2 * thick },                    // left
        { r->x + r->w - thick, r->y + thick, thick, r->h - 2 * thick },     // right
    };
    for (int i = 0; i < 4; i++)
        if (strips[i].h > 0) SDL_RenderFillRect(rend, &strips[i]);
}

int ui_text_y(TTF_Font *font, int fallback_px, int band_y, int band_h) {
    const int fh = font ? TTF_FontHeight(font) : fallback_px;
    return band_y + (band_h - fh) / 2;
}

int ui_text_y_role(const AppContext *ctx, UiFontRole role, int band_y, int band_h) {
    TTF_Font *f = NULL;
    if ((int)role < 0 || (int)role >= UI_FONT_ROLES) return band_y;
    switch (role) {
    case UI_FONT_LIST:   f = ctx->render.font_list;   break;
    case UI_FONT_HEADER: f = ctx->render.font_header; break;
    case UI_FONT_FOOTER: f = ctx->render.font_footer; break;
    case UI_FONT_MENU:   f = ctx->render.font_menu;   break;
    case UI_FONT_HEX:    f = ctx->render.font_hex;    break;
    case UI_FONT_ROLES:  break;
    }
    return ui_text_y(f, ctx->render.ui.font_px[role], band_y, band_h);
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
void ui_fill_round_rect(AppContext *ctx, const SDL_Rect *r, int radius, SDL_Color c) {
    SDL_Rect spans[UI_ROUND_FILL_MAX];
    int n = ui_round_fill_spans(r, radius, spans, UI_ROUND_FILL_MAX);
    if (n <= 0) return;
    SDL_SetRenderDrawColor(ctx->render.renderer, c.r, c.g, c.b, c.a);
    SDL_RenderFillRects(ctx->render.renderer, spans, n);
}

void ui_stroke_round_rect(AppContext *ctx, const SDL_Rect *r, int radius, int thick, SDL_Color c) {
    SDL_Rect spans[UI_ROUND_OUTLINE_MAX];
    int n = ui_round_outline_spans(r, radius, thick, spans, UI_ROUND_OUTLINE_MAX);
    if (n <= 0) return;
    SDL_SetRenderDrawColor(ctx->render.renderer, c.r, c.g, c.b, c.a);
    SDL_RenderFillRects(ctx->render.renderer, spans, n);
}

void ui_draw_chevron(AppContext *ctx, const SDL_Rect *box, int thick, bool point_right, SDL_Color c) {
    SDL_Rect spans[UI_CHEVRON_MAX];
    int n = ui_chevron_spans(box, thick, point_right, spans, UI_CHEVRON_MAX);
    if (n <= 0) return;
    SDL_SetRenderDrawColor(ctx->render.renderer, c.r, c.g, c.b, c.a);
    SDL_RenderFillRects(ctx->render.renderer, spans, n);
}

void ui_draw_icon_tinted(AppContext *ctx, SDL_Texture *icon, const SDL_Rect *dst,
                         SDL_Color tint, Uint8 alpha) {
    if (!icon) return;
    SDL_SetTextureAlphaMod(icon, alpha);
    if (ctx->config.cfg.tint_icons) SDL_SetTextureColorMod(icon, tint.r, tint.g, tint.b);
    SDL_RenderCopy(ctx->render.renderer, icon, NULL, dst);
    SDL_SetTextureColorMod(icon, 255, 255, 255);
}

// The Flat footer band: a faint fill and a hairline on top
static void draw_footer_band(AppContext *ctx, int screen_w, int bar_y, int bar_h) {
    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    SDL_Rect bar = {0, bar_y, screen_w, bar_h};
    SDL_SetRenderDrawColor(rend, P->bar_fill.r, P->bar_fill.g, P->bar_fill.b, 255);
    SDL_RenderFillRect(rend, &bar);
    SDL_Rect hair = {0, bar_y, screen_w, ui_len(ctx, 1)};
    SDL_SetRenderDrawColor(rend, P->bar_rule.r, P->bar_rule.g, P->bar_rule.b, 255);
    SDL_RenderFillRect(rend, &hair);
}

// ---------------------------------------------------------------------------
// The hint line with key badges (see hint_line.h, hint_markup.h)
// ---------------------------------------------------------------------------
typedef struct { int key_h, pad, radius; } BadgeMetrics;

static BadgeMetrics badge_metrics(const AppContext *ctx) {
    const int s = ui_small_px(ctx->render.ui.font_px[UI_FONT_FOOTER]);       // the small footer font's size
    BadgeMetrics b;
    b.key_h = (3 * s + 1) / 2;
    b.pad = SDL_max(3, 6 * s / 10);
    b.radius = SDL_max(2, b.key_h / 4);
    return b;
}

// The label's width through TTF (only on a cache miss; the layout is cached)
static int measure(TTF_Font *f, const char *s) {
    int w = 0;
    if (f && s[0] && TTF_SizeUTF8(f, s, &w, NULL) != 0) w = 0;
    return w;
}

static int badge_width(const BadgeMetrics *b, TTF_Font *kf, const char *label) {
    return SDL_max(b->key_h, measure(kf, label) + 2 * b->pad);
}

// The text of a text run, or the live value for {val}, as it is measured and drawn: control bytes
// shown as '?' and a partial character at the end trimmed (the sanitiser does both)
static void hint_run_text(const HintSpec *spec, const HintRun *r, char *out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (r->is_token) {
        if (spec->value) text_fit_sanitise(spec->value, out, cap);
        return;
    }
    char raw[TEXT_FIT_OUT_LEN];
    const int len = SDL_min(r->len, (int)sizeof(raw) - 1);
    memcpy(raw, spec->markup + r->start, (size_t)len);
    raw[len] = '\0';
    text_fit_sanitise(raw, out, cap);
}

// spec resolved for avail pixels: the parsed markup, what each token resolves to now, and the layout
typedef struct {
    HintMarkup m;
    char full[HINT_MAX_RUNS][HINT_LABEL_MAX], shrt[HINT_MAX_RUNS][HINT_LABEL_MAX];
    bool ok[HINT_MAX_RUNS];
    HintLayout L;
} HintResolved;

// Parse, resolve the labels (looked up every frame: a few lookups, no measuring) and lay out through the
// cache.  False if there is nothing to show (no markup, no font, markup that does not parse, no segments).
static bool hint_resolve(AppContext *ctx, const HintSpec *spec, int avail, HintResolved *R) {
    HintMarkup *const m = &R->m;
    if (!spec || !spec->markup || avail <= 0 || !hint_markup_parse(spec->markup, m) || m->nsegs == 0) return false;
    TTF_Font *tf = ctx->render.font_footer ? ctx->render.font_footer : ctx->render.font_list;
    TTF_Font *kf = ctx->render.font_small[FONT_SMALL_FOOT] ? ctx->render.font_small[FONT_SMALL_FOOT] : tf;
    if (!tf) return false;
    const BadgeMetrics bm = badge_metrics(ctx);
    const bool has_value = spec->value && spec->value[0];

    // (entries of runs that are not button badges stay false / empty: the cache key compares them)
    memset(R->full, 0, sizeof(R->full));
    memset(R->shrt, 0, sizeof(R->shrt));
    memset(R->ok, 0, sizeof(R->ok));
    char (*full)[HINT_LABEL_MAX] = R->full, (*shrt)[HINT_LABEL_MAX] = R->shrt;
    bool *ok = R->ok;
    for (int i = 0; i < m->nruns; i++) {
        if (!m->runs[i].is_token) continue;
        const HintToken t = m->runs[i].tok;
        if (hint_token_is_button(t)) ok[i] = hint_key_label(ctx, t, full[i], sizeof(full[i]), shrt[i], sizeof(shrt[i]));
        else if (t == HT_VAL)        ok[i] = has_value;
        else                         ok[i] = true;                          // an arrow badge
    }
    // The cache key holds the markup, value, labels and sizes exactly (no hashes)
    const HintCacheKey key = { spec->markup, spec->value, font_epoch(ctx), avail, ctx->render.ui.font_px[UI_FONT_FOOTER],
                               ctx->render.ui.num, ctx->render.ui.den, spec->prot, m->nruns, ok,
                               (const char (*)[HINT_LABEL_MAX])full, (const char (*)[HINT_LABEL_MAX])shrt };
    const HintLayout *c = hint_cache_get(&ctx->render.hint_cache, &key, render_frame_count());
    if (c) { R->L = *c; return true; }
    // A miss: measure every run once
    HintRunInfo info[HINT_MAX_RUNS];
    for (int i = 0; i < m->nruns; i++) {
        const HintRun *r = &m->runs[i];
        info[i] = (HintRunInfo){ true, 0, 0 };
        if (!r->is_token || r->tok == HT_VAL) {                          // text, or the live value (as drawn: sanitised)
            char buf[TEXT_FIT_OUT_LEN];
            hint_run_text(spec, r, buf, sizeof(buf));
            info[i].visible = ok[i] || !r->is_token;
            info[i].w_full = info[i].w_short = measure(tf, buf);
        } else if (r->tok == HT_UD || r->tok == HT_LR) {
            info[i].w_full = info[i].w_short = bm.key_h * 2 + bm.pad / 2;
        } else {
            info[i].visible = ok[i];
            if (ok[i]) {
                info[i].w_full = badge_width(&bm, kf, full[i]);
                info[i].w_short = badge_width(&bm, kf, shrt[i]);
            }
        }
    }
    const HintLineMetrics met = { ui_len(ctx, 3), ui_len(ctx, 6), 3 * measure(tf, " ") };
    hint_line_layout(m, info, &met, &spec->prot, avail, &R->L);
    hint_cache_put(&ctx->render.hint_cache, &key, &R->L, render_frame_count());
    return true;
}

int ui_hint_width(AppContext *ctx, const HintSpec *spec) {
    HintResolved R;
    if (!hint_resolve(ctx, spec, UI_DIM_MAX, &R)) return 0;
    return SDL_clamp(R.L.width, 0, UI_DIM_MAX);
}

// Draw the markup of spec in area: the badges in outline, the labels in label_col, the text in text_col
static void hint_line_draw(AppContext *ctx, const HintSpec *spec, const SDL_Rect *area, bool modal) {
    if (!spec || area->w <= 0 || area->h <= 0) return;
    HintResolved R;
    if (!hint_resolve(ctx, spec, area->w, &R)) return;
    const HintMarkup m = R.m;
    const HintLayout *L = &R.L;
    char (*full)[HINT_LABEL_MAX] = R.full, (*shrt)[HINT_LABEL_MAX] = R.shrt;
    const bool *ok = R.ok;
    TTF_Font *tf = ctx->render.font_footer ? ctx->render.font_footer : ctx->render.font_list;
    TTF_Font *kf = ctx->render.font_small[FONT_SMALL_FOOT] ? ctx->render.font_small[FONT_SMALL_FOOT] : tf;
    const FlatPalette *P = ui_flat_palette(ctx);
    const BadgeMetrics bm = badge_metrics(ctx);
    const bool has_value = spec->value && spec->value[0];

    SDL_Renderer *rend = ctx->render.renderer;
    const SDL_Color outline = modal ? P->modal_dim : P->bar_text;
    const SDL_Color label_col = modal ? P->modal_text : P->bar_key;
    const SDL_Color text_col = spec->warn ? (modal ? P->modal_warn : P->bar_marked) : (modal ? P->modal_dim : P->bar_text);
    const int text_y = ui_text_y(tf, ctx->render.ui.font_px[UI_FONT_FOOTER], area->y, area->h);
    const int key_y = area->y + (area->h - bm.key_h) / 2;
    // A line made only of protected segments may be wider than its area: nothing is drawn outside it
    SDL_Rect prev_clip;
    const bool had_clip = SDL_RenderIsClipEnabled(rend) == SDL_TRUE;
    SDL_RenderGetClipRect(rend, &prev_clip);
    SDL_Rect clip = *area;
    if (had_clip && !SDL_IntersectRect(&prev_clip, area, &clip)) clip = (SDL_Rect){ area->x, area->y, 0, 0 };
    SDL_RenderSetClipRect(rend, &clip);
    for (int i = 0; i < m.nruns; i++) {
        if (!L->run_visible[i]) continue;
        const HintRun *r = &m.runs[i];
        // The live state is checked again, whatever the cached layout says: a value that is gone or a button
        // that cannot be shown now is not drawn
        if (r->is_token && r->tok == HT_VAL && !has_value) continue;
        if (r->is_token && hint_token_is_button(r->tok) && !ok[i]) continue;
        const int x = area->x + L->run_x[i];
        if (!r->is_token || r->tok == HT_VAL) {                  // text, or the live value (sanitised)
            char buf[TEXT_FIT_OUT_LEN], fit[TEXT_FIT_OUT_LEN];
            hint_run_text(spec, r, buf, sizeof(buf));
            if (i == L->cut_run) { ui_fit_text(ctx, tf, buf, L->cut_w, false, fit); draw_txt(tf, fit, x, text_y, text_col); }
            else draw_txt(tf, buf, x, text_y, text_col);
            continue;
        }
        SDL_Rect b = { x, key_y, L->run_w[i], bm.key_h };
        ui_stroke_round_rect(ctx, &b, bm.radius, SDL_max(1, ui_len(ctx, 1)), outline);
        if (r->tok == HT_UD || r->tok == HT_LR) {
            // two arrow heads side by side (left/right) or one above the other (up/down)
            const int sz = SDL_max(4, bm.key_h / 3);
            SDL_Rect spans[UI_ARROW_MAX];
            SDL_Rect a1, a2;
            const UiArrowDir d1 = r->tok == HT_UD ? UI_ARROW_UP : UI_ARROW_LEFT, d2 = r->tok == HT_UD ? UI_ARROW_DOWN : UI_ARROW_RIGHT;
            if (r->tok == HT_UD) {
                a1 = (SDL_Rect){ b.x + (b.w - sz) / 2, b.y + b.h / 2 - sz - 1, sz, sz };
                a2 = (SDL_Rect){ b.x + (b.w - sz) / 2, b.y + b.h / 2 + 1, sz, sz };
            } else {
                a1 = (SDL_Rect){ b.x + b.w / 2 - sz - 1, b.y + (b.h - sz) / 2, sz, sz };
                a2 = (SDL_Rect){ b.x + b.w / 2 + 1, b.y + (b.h - sz) / 2, sz, sz };
            }
            SDL_SetRenderDrawColor(rend, label_col.r, label_col.g, label_col.b, 255);
            int n = ui_arrow_spans(&a1, d1, spans, UI_ARROW_MAX);
            if (n > 0) SDL_RenderFillRects(rend, spans, n);
            n = ui_arrow_spans(&a2, d2, spans, UI_ARROW_MAX);
            if (n > 0) SDL_RenderFillRects(rend, spans, n);
        } else {
            const char *label = L->short_labels ? shrt[i] : full[i];
            char fit[TEXT_FIT_OUT_LEN];
            const int lw = kf ? ui_fit_text(ctx, kf, label, UI_DIM_MAX, false, fit) : 0;     // (cached: no TTF_Size in a steady frame)
            draw_txt(kf, label, b.x + (b.w - lw) / 2, ui_text_y(kf, ctx->render.ui.font_px[UI_FONT_FOOTER], b.y, b.h), label_col);
        }
    }
    SDL_RenderSetClipRect(rend, had_clip ? &prev_clip : NULL);
}

int ui_draw_footer_hints(AppContext *ctx, const HintSpec *spec, int margin, int screen_w, int screen_h, int reserve_right) {
    const int bar_h = ui_footer_bar_h(ctx), bar_y = screen_h - bar_h;
    draw_footer_band(ctx, screen_w, bar_y, bar_h);
    const SDL_Rect area = { margin, bar_y, SDL_max(0, screen_w - 2 * margin - SDL_max(0, reserve_right)), bar_h };
    hint_line_draw(ctx, spec, &area, false);
    return ui_text_y_role(ctx, UI_FONT_FOOTER, bar_y, bar_h);
}

void ui_flat_hints(AppContext *ctx, const FlatModal *mod, const HintSpec *spec) {
    if (mod->hint.w <= 0 || mod->hint.h <= 0) return;
    hint_line_draw(ctx, spec, &mod->hint, true);
}

void ui_flat_page_header(AppContext *ctx, int band_y, int band_h, int view_w, const char *title,
                         const char *tag, const char *right, const char *centre) {
    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    TTF_Font *tf = ctx->render.font_header;
    TTF_Font *sf = ctx->render.font_small[FONT_SMALL_HEAD] ? ctx->render.font_small[FONT_SMALL_HEAD] : ctx->render.font_header;
    const int inset = ui_len(ctx, 5), gap = ui_len(ctx, 16);
    char safe[TEXT_FIT_SRC_LEN], buf[TEXT_FIT_OUT_LEN], rbuf[TEXT_FIT_OUT_LEN], cbuf[TEXT_FIT_OUT_LEN];

    // The hairline along the band's bottom edge
    SDL_Rect hair = { 0, band_y + band_h - SDL_max(1, ui_len(ctx, 1)), view_w, SDL_max(1, ui_len(ctx, 1)) };
    SDL_SetRenderDrawColor(rend, P->rule.r, P->rule.g, P->rule.b, 255);
    SDL_RenderFillRect(rend, &hair);

    const int avail = SDL_max(0, view_w - 2 * inset);
    // Secondary texts at their natural width, the right one first (at most 55% of the band: the
    // hex viewer's values are long), the centre one cut to a third of it
    int rw = 0, cw = 0;
    rbuf[0] = cbuf[0] = '\0';
    if (right && sf)  rw = ui_fit_text(ctx, sf, right,  SDL_max(0, avail * 55 / 100), false, rbuf);
    if (centre && sf) cw = ui_fit_text(ctx, sf, centre, SDL_max(0, avail / 3), false, cbuf);
    const int cx = (view_w - cw) / 2;
    // The centre text must fit between the title area and the right text; if not, it is dropped
    if (cw > 0 && (cx < inset || (rw > 0 && cx + cw + gap > view_w - inset - rw))) cw = 0;
    // The title gets the room left of the centre text, or of the right text; the tag's room is
    // taken off first and the tag is drawn whole after the (possibly cut) name
    int title_room = avail - (rw > 0 ? rw + gap : 0);
    if (cw > 0) title_room = SDL_min(title_room, cx - gap - inset);
    char tbuf[TEXT_FIT_OUT_LEN];
    int tagw = 0;
    tbuf[0] = '\0';
    if (tag && tag[0] && tf && title_room > 0) {
        char tsafe[TEXT_FIT_SRC_LEN];
        text_fit_sanitise(tag, tsafe, sizeof(tsafe));
        tagw = ui_fit_text(ctx, tf, tsafe, title_room, false, tbuf);
    }
    text_fit_sanitise(title ? title : "", safe, sizeof(safe));
    if (tf && title_room > 0) {
        const int ty = ui_text_y_role(ctx, UI_FONT_HEADER, band_y, band_h);
        const int namew = ui_fit_text(ctx, tf, safe, SDL_max(0, title_room - tagw), false, buf);
        draw_txt(tf, buf, inset, ty, P->accent);
        if (tagw > 0) draw_txt(tf, tbuf, inset + namew, ty, P->accent);
    }
    if (sf && rw > 0)
        draw_txt(sf, rbuf, view_w - inset - rw, ui_text_y(sf, ctx->render.ui.font_px[UI_FONT_HEADER], band_y, band_h), P->dim);
    if (sf && cw > 0 && cx >= inset)
        draw_txt(sf, cbuf, cx, ui_text_y(sf, ctx->render.ui.font_px[UI_FONT_HEADER], band_y, band_h), P->dim);
}

void ui_flat_toast(AppContext *ctx, const char *msg, int keep_clear) {
    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    TTF_Font *f = ctx->render.font_menu;
    char text[TEXT_FIT_OUT_LEN];
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);

    // Its natural width (cached: not measured again for the same text), cut to the view
    const int nat = ui_fit_text(ctx, f, msg, UI_DIM_MAX, false, text);
    FlatToast t;
    flat_toast_layout(&fm, ctx->render.view_w, ctx->render.view_h, ui_footer_bar_h(ctx), nat, keep_clear, &t);
    ui_fit_text(ctx, f, msg, t.text.w, false, text);

    SDL_SetRenderDrawColor(rend, P->toast_fill.r, P->toast_fill.g, P->toast_fill.b, 255);
    SDL_RenderFillRect(rend, &t.box);
    ui_draw_border(ctx, &t.box, ui_len(ctx, 1), P->toast_edge);
    SDL_SetRenderDrawColor(rend, P->toast_bar.r, P->toast_bar.g, P->toast_bar.b, 255);   // the accent bar, over the edge's left end
    SDL_RenderFillRect(rend, &t.bar);
    if (f) draw_txt(f, text, t.text.x, ui_text_y_role(ctx, UI_FONT_MENU, t.box.y, t.box.h), P->toast_text);
}

// ---------------------------------------------------------------------------
// The Flat modal
// ---------------------------------------------------------------------------
void ui_flat_metrics(const AppContext *ctx, FlatMetrics *m) {
    const AppRender *r = &ctx->render;
    flat_metrics(&r->ui, r->font_header ? TTF_FontHeight(r->font_header) : 0,
                 r->font_menu ? TTF_FontHeight(r->font_menu) : 0,
                 r->font_footer ? TTF_FontHeight(r->font_footer) : 0, m);
}

void ui_flat_backdrop(AppContext *ctx) {
    SDL_Renderer *rend = ctx->render.renderer;
    SDL_BlendMode prev = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(rend, &prev);
    SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(rend, 0, 0, 0, FLAT_BACKDROP_ALPHA);
    SDL_Rect scr = { 0, 0, ctx->render.view_w, ctx->render.view_h };
    SDL_RenderFillRect(rend, &scr);
    SDL_SetRenderDrawBlendMode(rend, prev);
}

void ui_flat_modal_frame(AppContext *ctx, const FlatModal *mod, const char *title) {
    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    if (mod->box.w <= 0 || mod->box.h <= 0) return;
    SDL_SetRenderDrawColor(rend, P->modal_fill.r, P->modal_fill.g, P->modal_fill.b, 255);
    SDL_RenderFillRect(rend, &mod->box);
    ui_draw_border(ctx, &mod->box, ui_len(ctx, 1), P->modal_edge);
    SDL_SetRenderDrawColor(rend, P->modal_stripe.r, P->modal_stripe.g, P->modal_stripe.b, 255);
    SDL_RenderFillRect(rend, &mod->stripe);
    SDL_RenderSetClipRect(rend, &mod->box);
    if (title && mod->title.w > 0 && mod->title.h > 0 && ctx->render.font_header) {
        char text[TEXT_FIT_OUT_LEN];
        ui_fit_text(ctx, ctx->render.font_header, title, mod->title.w, false, text);
        draw_txt(ctx->render.font_header, text, mod->title.x,
                 ui_text_y(ctx->render.font_header, ctx->render.ui.font_px[UI_FONT_HEADER], mod->title.y, mod->title.h),
                 P->modal_text);
    }
}

void ui_flat_modal_title(AppContext *ctx, const FlatModal *mod, const char *title, SDL_Color col, int indent) {
    TTF_Font *f = ctx->render.font_header;
    if (!title || !f || mod->title.w <= 0 || mod->title.h <= 0) return;
    char text[TEXT_FIT_OUT_LEN];
    ui_fit_text(ctx, f, title, SDL_max(0, mod->title.w - indent), false, text);
    draw_txt(f, text, mod->title.x + indent,
             ui_text_y(f, ctx->render.ui.font_px[UI_FONT_HEADER], mod->title.y, mod->title.h), col);
}

void ui_flat_body_line(AppContext *ctx, const FlatModal *mod, int idx, const char *text, SDL_Color col) {
    TTF_Font *f = ctx->render.font_menu;
    if (!text || !f || idx < 0 || idx >= mod->body_lines_shown || mod->body.w <= 0) return;
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    char out[TEXT_FIT_OUT_LEN];
    ui_fit_text(ctx, f, text, mod->body.w, false, out);
    draw_txt(f, out, mod->body.x, ui_text_y(f, ctx->render.ui.font_px[UI_FONT_MENU], mod->body.y + idx * fm.line_h, fm.line_h), col);
}

void ui_flat_list_rows(AppContext *ctx, const FlatModal *mod, const FlatRow *rows, int count, int sel) {
    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    TTF_Font *f = ctx->render.font_menu;
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    bool icons = false;
    for (int i = 0; i < count; i++) if (rows[i].icon) { icons = true; break; }
    char text[TEXT_FIT_OUT_LEN];
    for (int i = 0; i < mod->shown_rows; i++) {
        const int idx = mod->first_row + i;
        SDL_Rect row;
        if (idx >= count || !flat_modal_row(mod, i, &row)) continue;
        const FlatRow *fr = &rows[idx];
        const bool on = (idx == sel);
        FlatRowParts p;
        flat_row_parts(&fm, &row, icons, fr->chevron, &p);
        if (on) {
            SDL_SetRenderDrawColor(rend, P->modal_sel_fill.r, P->modal_sel_fill.g, P->modal_sel_fill.b, 255);
            SDL_RenderFillRect(rend, &p.row);
            SDL_SetRenderDrawColor(rend, P->modal_sel_accent.r, P->modal_sel_accent.g, P->modal_sel_accent.b, 255);
            SDL_RenderFillRect(rend, &p.bar);
        }
        SDL_Color col = on ? P->modal_sel_text : P->modal_text;
        if (fr->disabled)    col = P->modal_dim;
        else if (fr->warn)   col = on ? P->modal_sel_warn : P->modal_warn;
        else if (fr->active) col = on ? P->modal_sel_warn : P->modal_warn;      // (the theme's marked colour)
        // Icons are quieter than the label: dim, the selected row's in the accent, a disabled
        // row's dimmer still (alpha 80); an active or warning row keeps its colour
        SDL_Color icol = on ? P->modal_sel_accent : P->modal_dim;
        if (!fr->disabled && (fr->warn || fr->active)) icol = col;
        if (fr->icon && p.icon.w > 0) ui_draw_icon_tinted(ctx, fr->icon, &p.icon, icol, fr->disabled ? 80 : 255);
        if (fr->chevron && p.chevron.w > 0) ui_draw_chevron(ctx, &p.chevron, SDL_max(1, ui_len(ctx, 2)), true, col);
        if (f && fr->label && p.label.w > 0) {
            ui_fit_text(ctx, f, fr->label, p.label.w, false, text);
            draw_txt(f, text, p.label.x, ui_text_y_role(ctx, UI_FONT_MENU, row.y, row.h), col);
        }
    }

    // A windowed list: a thin scrollbar in the right padding (the rows' texts stop before it)
    if (mod->total_rows > mod->shown_rows && mod->shown_rows > 0)
        ui_flat_scrollbar(ctx, &mod->list, mod->total_rows, mod->shown_rows, mod->first_row);
}

void ui_flat_scrollbar(AppContext *ctx, const SDL_Rect *area, int count, int page, int top) {
    const FlatPalette *P = ui_flat_palette(ctx);
    const int sbw = SDL_max(1, ui_len(ctx, 4)), pad = ui_len(ctx, 2);
    SDL_Rect track = { area->x + area->w - sbw - pad, area->y, sbw, area->h };
    SDL_Rect thumb;
    if (track.x >= area->x && exp_scrollbar(&track, count, page, top, SDL_max(ui_len(ctx, 12), 2), &thumb)) {
        ui_fill_round_rect(ctx, &track, track.w / 2, P->modal_edge);
        ui_fill_round_rect(ctx, &thumb, thumb.w / 2, P->modal_dim);
    }
}

void ui_flat_progress(AppContext *ctx, const SDL_Rect *track, long long done, long long total) {
    const FlatPalette *P = ui_flat_palette(ctx);
    SDL_Rect fill;
    flat_progress_rects(track, done, total, &fill);
    // A rounded bar, no border: the track, then the filled part with the same rounding
    ui_fill_round_rect(ctx, track, track->h / 2, P->prog_track);
    if (fill.w > 0 && fill.h > 0) ui_fill_round_rect(ctx, &fill, SDL_min(fill.h, fill.w) / 2, P->prog_fill);
}

void ui_draw_choice_modal(AppContext *ctx, const char *title,
                          const char *const *choices, int count, int sel) {
    enum { CHOICE_MAX = 16 };                  // (the prompts have three)
    FlatRow rows[CHOICE_MAX];
    char text[TEXT_FIT_OUT_LEN];
    if (count > CHOICE_MAX) count = CHOICE_MAX;
    if (count < 0) count = 0;
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);

    // As wide as its widest text needs, but at least len(260) (the screen limit is the layout's)
    int content = ctx->render.font_header ? ui_fit_text(ctx, ctx->render.font_header, title, UI_DIM_MAX, false, text) : 0;
    for (int i = 0; i < count; i++) {
        rows[i] = (FlatRow){ NULL, choices[i], false, false, false, false };
        if (ctx->render.font_menu)
            content = SDL_max(content, ui_fit_text(ctx, ctx->render.font_menu, choices[i], UI_DIM_MAX, false, text));
    }
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 260), .content_w = content,
                                 .has_title = true, .rows = count, .sel = sel };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);

    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_list_rows(ctx, &mod, rows, count, sel);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}
