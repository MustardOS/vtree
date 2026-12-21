// ui_colour.c — colour arithmetic for theme-derived UI colours
#include "ui_colour.h"
#include <math.h>

static double linear(Uint8 c) {
    double v = c / 255.0;
    return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static double luminance(SDL_Color c) {
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
}

double ui_contrast(SDL_Color a, SDL_Color b) {
    double la = luminance(a), lb = luminance(b);
    if (la < lb) { double t = la; la = lb; lb = t; }
    return (la + 0.05) / (lb + 0.05);
}

SDL_Color ui_opaque(SDL_Color c) { c.a = 255; return c; }

SDL_Color ui_mix(SDL_Color base, SDL_Color top, int pct) {
    SDL_Color c;
    c.r = (Uint8)((base.r * (100 - pct) + top.r * pct + 50) / 100);
    c.g = (Uint8)((base.g * (100 - pct) + top.g * pct + 50) / 100);
    c.b = (Uint8)((base.b * (100 - pct) + top.b * pct + 50) / 100);
    c.a = 255;
    return c;
}

SDL_Color ui_better_of(SDL_Color a, SDL_Color b, SDL_Color against) {
    return ui_contrast(a, against) >= ui_contrast(b, against) ? ui_opaque(a) : ui_opaque(b);
}

SDL_Color ui_dim_on(SDL_Color bg, SDL_Color text_disabled, SDL_Color text) {
    if (ui_contrast(text_disabled, bg) >= 2.0) return ui_opaque(text_disabled);
    return ui_mix(bg, text, 50);
}

SDL_Color ui_ensure_contrast(SDL_Color fg, SDL_Color bg, double min, SDL_Color toward) {
    for (int pct = 0; pct <= 100; pct += 5) {
        SDL_Color c = pct == 0 ? ui_opaque(fg) : ui_mix(fg, toward, pct);
        if (ui_contrast(c, bg) >= min) return c;
    }
    return ui_opaque(toward);
}

SDL_Color ui_tint_until(SDL_Color base, SDL_Color toward, double min) {
    for (int pct = 0; pct <= 100; pct += 2) {
        SDL_Color c = ui_mix(base, toward, pct);
        if (ui_contrast(c, base) >= min) return c;
    }
    return ui_opaque(toward);
}
