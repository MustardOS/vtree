#ifndef FLAT_PALETTE_H
#define FLAT_PALETTE_H

#include <SDL2/SDL.h>
#include "vtree_types.h"

/* The colours of the Flat look, derived from the active Theme.  Pure computation (no SDL
 * calls, no state), so the host tests run it without a display.  Every colour is opaque;
 * the contrast each pair keeps is checked by tests/flat_palette_test.c over the shipped
 * themes.  The settings page, the explorer and the shared dialogs draw from this.
 *
 * Text on a surface is chosen against that surface: a theme's own colour is used if it
 * reads well, otherwise it is nudged towards the text colour (or black or white). */

#define FLAT_BACKDROP_ALPHA 160        /* the dim layer behind a modal: black at this alpha */

typedef struct {
    SDL_Color page, text, dim, rule, accent;            /* the page, its text, quiet text, hairlines, accent */
    SDL_Color sel_fill, sel_text, sel_dim, sel_accent;  /* the selected row */
    SDL_Color marked, sel_marked;                       /* marked entries, on the page and on a selected row */
    SDL_Color link, sel_link;                           /* symlinks */
    SDL_Color cut;                                      /* entries on the clipboard to be moved */
    SDL_Color bar_fill, bar_text, bar_rule;             /* the faint status band at the foot */
    SDL_Color bar_marked;                               /* the marked count and its check mark on bar_fill */
    SDL_Color bar_key;                                  /* the label of a key badge in the hint line, on bar_fill (4.5:1) */
    SDL_Color sb_track, sb_thumb;                       /* scrollbar */
    SDL_Color prog_track, prog_fill;                    /* progress bars (inside a modal) */
    SDL_Color modal_fill;                               /* opaque (the theme's MenuBg without its alpha) */
    SDL_Color modal_text, modal_dim, modal_edge, modal_stripe;
    SDL_Color modal_sel_fill, modal_sel_text, modal_sel_accent;
    SDL_Color modal_warn, modal_sel_warn;               /* a warning line in a modal, normal and selected */
    SDL_Color toast_fill, toast_edge, toast_bar, toast_text;
} FlatPalette;

void flat_palette(const Theme *t, FlatPalette *out);

/* The palette of the last theme asked for, held by the owner (AppRender): see ui_flat_palette(). */
typedef struct {
    bool        valid;
    Theme       theme;      /* the theme pal was made for */
    FlatPalette pal;
} FlatPaletteCache;

/* text, if it reads at least min on fill, else nudged towards black or white. */
SDL_Color flat_readable(SDL_Color text, SDL_Color fill, double min);

#endif /* FLAT_PALETTE_H */
