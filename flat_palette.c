// flat_palette.c — the Flat colours derived from a theme (pure; see flat_palette.h)
#include "flat_palette.h"
#include "ui_colour.h"

static SDL_Color extreme_for(SDL_Color fill) {
    const SDL_Color white = { 255, 255, 255, 255 }, black = { 0, 0, 0, 255 };
    return ui_better_of(white, black, fill);
}

// The faintest tint of base towards `toward` that is visible (1.25:1) on base;
// towards text instead if toward cannot make it.
static SDL_Color sel_tint(SDL_Color base, SDL_Color toward, SDL_Color text) {
    SDL_Color c = ui_tint_until(base, toward, 1.25);
    if (ui_contrast(c, base) >= 1.25) return c;
    return ui_tint_until(base, text, 1.25);
}

SDL_Color flat_readable(SDL_Color text, SDL_Color fill, double min) {
    return ui_ensure_contrast(text, fill, min, extreme_for(fill));
}

// The dim text colour on bg: the theme's text_disabled (or a mix) if it reads at
// least 2:1 on bg and stays visibly different from text (1.5:1); otherwise the
// faintest tint of bg towards text that reads 2:1.  text must itself read well on
// bg (4.5), which flat_palette makes sure of, so the fallback always works.
static SDL_Color dim_for(SDL_Color bg, SDL_Color text_disabled, SDL_Color text) {
    SDL_Color d = ui_dim_on(bg, text_disabled, text);
    if (ui_contrast(d, bg) < 2.0 || ui_contrast(text, d) < 1.5) d = ui_tint_until(bg, text, 2.0);
    return d;
}

void flat_palette(const Theme *t, FlatPalette *o) {
    const SDL_Color page = ui_opaque(t->bg), text = ui_opaque(t->text);
    o->page = page;
    o->text = flat_readable(text, page, 4.5);
    o->dim  = dim_for(page, t->text_disabled, o->text);
    o->rule = ui_tint_until(page, o->text, 1.15);
    // The accent is the theme's Accent key, or LinkText if it has none (theme_accent); the
    // symlink and copied-item colours below stay on LinkText
    const SDL_Color acc = theme_accent(t);
    o->accent = ui_ensure_contrast(acc, page, 3.0, o->text);

    o->sel_fill = sel_tint(page, t->highlight_bg, o->text);
    o->sel_text = flat_readable(ui_better_of(o->text, t->highlight_text, o->sel_fill), o->sel_fill, 4.5);
    o->sel_dim  = dim_for(o->sel_fill, t->text_disabled, o->sel_text);
    o->sel_accent = ui_ensure_contrast(acc, o->sel_fill, 3.0, o->sel_text);

    // Marked entries and symlinks: the theme's colours, kept readable on the page and
    // on the selected row (3:1, as large text)
    o->marked     = ui_ensure_contrast(t->marked, page, 3.0, o->text);
    o->sel_marked = ui_ensure_contrast(t->marked, o->sel_fill, 3.0, o->sel_text);
    o->link       = ui_ensure_contrast(t->link, page, 3.0, o->text);
    o->sel_link   = ui_ensure_contrast(t->link, o->sel_fill, 3.0, o->sel_text);
    o->cut        = o->dim;                                  // an entry waiting to be moved is dimmed

    // The status band: a hair lighter or darker than the page, with the dim text on it
    o->bar_fill = ui_tint_until(page, o->text, 1.10);
    o->bar_text = ui_ensure_contrast(o->dim, o->bar_fill, 3.0, o->text);
    o->bar_rule = o->rule;
    o->bar_marked = ui_ensure_contrast(t->marked, o->bar_fill, 3.0, o->text);
    o->bar_key = flat_readable(o->text, o->bar_fill, 4.5);

    o->sb_track = o->rule;
    o->sb_thumb = o->dim;

    const SDL_Color menu = ui_opaque(t->menu_bg);
    o->modal_fill = menu;
    o->modal_text = flat_readable(text, menu, 4.5);
    o->modal_dim  = dim_for(menu, t->text_disabled, o->modal_text);
    o->modal_edge = ui_ensure_contrast(t->menu_border, menu, 1.5, o->modal_text);
    o->modal_stripe = ui_ensure_contrast(acc, menu, 3.0, o->modal_text);
    o->modal_sel_fill = sel_tint(menu, t->highlight_bg, o->modal_text);
    o->modal_sel_text = flat_readable(ui_better_of(o->modal_text, t->highlight_text, o->modal_sel_fill),
                                      o->modal_sel_fill, 4.5);
    o->modal_sel_accent = ui_ensure_contrast(acc, o->modal_sel_fill, 3.0, o->modal_sel_text);
    o->modal_warn     = ui_ensure_contrast(t->marked, menu, 3.0, o->modal_text);
    o->modal_sel_warn = ui_ensure_contrast(t->marked, o->modal_sel_fill, 3.0, o->modal_sel_text);

    // Progress bars sit in a modal
    o->prog_track = ui_mix(menu, o->modal_text, 22);
    o->prog_fill  = o->modal_stripe;

    o->toast_fill = menu;
    o->toast_edge = o->modal_edge;
    o->toast_bar  = o->modal_stripe;
    o->toast_text = o->modal_text;
}
