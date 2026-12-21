#ifndef UI_COLOUR_H
#define UI_COLOUR_H

#include <SDL2/SDL_pixels.h>

/* Colour arithmetic for deriving UI colours from a theme: contrast, mixing and
 * choosing between colours.  Pure (no SDL calls, no state); the keyboard and
 * the settings page both use it, so their palettes follow one set of rules.
 * Alpha of an input is ignored and every result is opaque. */

/* WCAG 2 contrast ratio of two colours, 1.0 .. 21.0. */
double ui_contrast(SDL_Color a, SDL_Color b);

/* c with alpha 255. */
SDL_Color ui_opaque(SDL_Color c);

/* base moved pct percent of the way to top (pct 0..100). */
SDL_Color ui_mix(SDL_Color base, SDL_Color top, int pct);

/* Whichever of a and b contrasts more with against (a on a tie). */
SDL_Color ui_better_of(SDL_Color a, SDL_Color b, SDL_Color against);

/* text_disabled if it reads at least 2:1 on bg, else a 50% mix of bg and text. */
SDL_Color ui_dim_on(SDL_Color bg, SDL_Color text_disabled, SDL_Color text);

/* fg, moved towards `toward` in 5% steps until it contrasts at least min with
 * bg; the end of the road (toward itself) if it never does. */
SDL_Color ui_ensure_contrast(SDL_Color fg, SDL_Color bg, double min, SDL_Color toward);

/* base moved towards `toward` in 2% steps, starting at 0, until it contrasts at
 * least min with base itself; toward if it never does.  Gives the faintest tint
 * that is visible on base. */
SDL_Color ui_tint_until(SDL_Color base, SDL_Color toward, double min);

#endif /* UI_COLOUR_H */
