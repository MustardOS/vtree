// ui_scale.c — the screen scale and font sizes (pure; see ui_scale.h)
#include "ui_scale.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static const int base_px[UI_FONT_ROLES] = {
    UI_BASE_LIST, UI_BASE_HEADER, UI_BASE_FOOTER, UI_BASE_MENU, UI_BASE_HEX
};

int ui_scale_len(const UiScale *s, int base) {
    if (base <= 0) return 0;
    if (base > UI_LEN_MAX) base = UI_LEN_MAX;
    if (s->den <= 0) return base;              // a scale never made by ui_scale_compute: s = 1
    long long v = (2LL * base * s->num + s->den) / (2LL * s->den);
    return v < 1 ? 1 : (int)v;                 // at most 10000 * 16384 / 480: fits an int
}

int ui_small_px(int px) {
    const int lo = px < 9 ? px : 9;
    return clampi((72 * px + 50) / 100, lo, 128);
}

bool ui_scale_equal(const UiScale *a, const UiScale *b) {
    if (a->w != b->w || a->h != b->h || a->num != b->num || a->den != b->den || a->font_max != b->font_max) return false;
    for (int r = 0; r < UI_FONT_ROLES; r++)
        if (a->auto_px[r] != b->auto_px[r] || a->font_px[r] != b->font_px[r] || a->is_auto[r] != b->is_auto[r]) return false;
    return true;
}

void ui_scale_compute(int w, int h, const int override_px[UI_FONT_ROLES], UiScale *o) {
    memset(o, 0, sizeof(*o));
    o->w = clampi(w, 0, UI_DIM_MAX);
    o->h = clampi(h, 0, UI_DIM_MAX);
    // The smaller of w/640 and h/480: w/640 <= h/480 exactly when 3w <= 4h
    if (3 * o->w <= 4 * o->h) { o->num = o->w; o->den = UI_REF_W; }
    else                      { o->num = o->h; o->den = UI_REF_H; }
    o->font_max = clampi(ui_scale_len(o, UI_FONT_RANGE_BASE), UI_FONT_PX_MIN, UI_FONT_PX_ABS_MAX);
    for (int r = 0; r < UI_FONT_ROLES; r++) {
        o->auto_px[r] = clampi(ui_scale_len(o, base_px[r]), UI_FONT_PX_MIN, o->font_max);
        int ov = override_px ? override_px[r] : UI_FONT_AUTO;
        o->is_auto[r] = ov <= 0;
        o->font_px[r] = ov <= 0 ? o->auto_px[r] : clampi(ov, UI_FONT_PX_MIN, o->font_max);
    }
}

int ui_font_setting_parse(const char *v, bool *valid) {
    if (valid) *valid = true;
    if (!v) return UI_FONT_AUTO;
    while (*v == ' ' || *v == '\t') v++;
    size_t n = strlen(v);
    while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r' || v[n - 1] == '\n')) n--;
    if (n == 0) return UI_FONT_AUTO;
    if (n == 4 && (v[0] | 0x20) == 'a' && (v[1] | 0x20) == 'u' && (v[2] | 0x20) == 't' && (v[3] | 0x20) == 'o')
        return UI_FONT_AUTO;

    // Digits only (no sign, no text after them); at most INT_MAX
    long long acc = 0;
    for (size_t i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') { if (valid) *valid = false; return UI_FONT_AUTO; }
        acc = acc * 10 + (v[i] - '0');
        if (acc > INT_MAX) { if (valid) *valid = false; return UI_FONT_AUTO; }
    }
    if (acc == 0) return UI_FONT_AUTO;
    if (acc < UI_FONT_PX_MIN) return UI_FONT_PX_MIN;
    if (acc > UI_FONT_PX_ABS_MAX) return UI_FONT_PX_ABS_MAX;
    return (int)acc;
}

bool ui_parse_uint(const char *v, int max, int *out) {
    if (!v) return false;
    while (*v == ' ' || *v == '\t') v++;
    size_t n = strlen(v);
    while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r' || v[n - 1] == '\n')) n--;
    if (n == 0) return false;
    long long acc = 0;
    for (size_t i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') return false;
        acc = acc * 10 + (v[i] - '0');
        if (acc > max) return false;
    }
    *out = (int)acc;
    return true;
}

void ui_font_size_text(char *out, size_t cap, const char *tmpl, int px) {
    if (cap == 0) return;
    char num[16];
    snprintf(num, sizeof(num), "%d", px);
    size_t o = 0;
    bool ok = tmpl != NULL;
    int tokens = 0;
    // First pass: a template we understand has exactly one %d, and no other conversion
    for (const char *p = tmpl; ok && *p; p++) {
        if (*p != '%') continue;
        if (p[1] == 'd') { tokens++; p++; }
        else if (p[1] == '%') p++;
        else ok = false;
    }
    if (!ok || tokens != 1) { snprintf(out, cap, "%s (auto)", num); return; }
    for (const char *p = tmpl; *p && o + 1 < cap; p++) {
        if (*p == '%' && p[1] == 'd') {
            for (const char *q = num; *q && o + 1 < cap; q++) out[o++] = *q;
            p++;
        } else if (*p == '%' && p[1] == '%') {
            out[o++] = '%';
            p++;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

int ui_font_setting_step(const UiScale *s, UiFontRole r, int dir) {
    if ((int)r < 0 || (int)r >= UI_FONT_ROLES) return UI_FONT_AUTO;      // not a role: nothing to step
    int n = clampi(s->font_px[r] + (dir < 0 ? -1 : 1), UI_FONT_PX_MIN, s->font_max);
    return n == s->auto_px[r] ? UI_FONT_AUTO : n;
}

int ui_font_legacy_migrate(UiFontRole r, int v) {
    switch (r) {
    case UI_FONT_LIST:   return v == 18 ? UI_FONT_AUTO : v;
    case UI_FONT_HEADER: return (v == 14 || v == 18) ? UI_FONT_AUTO : v;
    case UI_FONT_FOOTER: return (v == 14 || v == 18) ? UI_FONT_AUTO : v;
    case UI_FONT_MENU:   return v == 18 ? UI_FONT_AUTO : v;
    case UI_FONT_HEX:    return v == 16 ? UI_FONT_AUTO : v;
    default:             return v;
    }
}
