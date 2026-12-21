// text_fit.c — fitting a text to a width with an ellipsis, and a small cache of
// the results (pure; see text_fit.h)
#include "text_fit.h"
#include <stdio.h>
#include <string.h>

static const char ellipsis[] = "\xe2\x80\xa6";      // U+2026

static bool is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

static void copy_bounded(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void text_fit_trim_partial(char *s) {
    const size_t n = strlen(s);
    if (n == 0) return;
    size_t b = n - 1;
    while (b > 0 && is_cont(s[b])) b--;
    const unsigned char lead = (unsigned char)s[b];
    if (is_cont(s[b])) return;                      // only stray continuation bytes: nothing to complete
    const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - b < need) s[b] = '\0';
}

void text_fit_key(const char *src, char *key) {
    copy_bounded(key, TEXT_FIT_SRC_LEN, src);
    if (strlen(key) == TEXT_FIT_SRC_LEN - 1) text_fit_trim_partial(key);   // cut at the limit: drop a partial character
}

bool text_fit_sanitise(const char *src, char *out, size_t cap) {
    if (cap == 0) return false;
    bool changed = false;
    size_t n = 0;
    for (; src[n] && n < cap - 1; n++) {
        const unsigned char c = (unsigned char)src[n];
        if (c < 0x20 || c == 0x7F) { out[n] = '?'; changed = true; }
        else out[n] = (char)c;
    }
    if (src[n]) {                                   // cut by the buffer
        changed = true;
        // The cut fell inside a character if the next source byte is a continuation byte:
        // drop the bytes of that character already copied, with its lead byte
        if (is_cont(src[n])) {
            while (n > 0 && is_cont(out[n - 1])) n--;
            if (n > 0) n--;
        }
    }
    out[n] = '\0';
    text_fit_trim_partial(out);                     // a source already cut mid-character (a fixed-size snprintf)
    return changed;
}

bool text_fit_sanitise_tail(const char *src, char *out, size_t cap) {
    if (cap == 0) return false;
    const size_t n = strlen(src);
    size_t start = 0;
    bool changed = false;
    if (n > cap - 1) {                              // too long: keep the end, from a character start
        start = n - (cap - 1);
        while (start < n && is_cont(src[start])) start++;
        changed = true;
    }
    size_t o = 0;
    for (size_t i = start; i < n; i++, o++) {
        const unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7F) { out[o] = '?'; changed = true; }
        else out[o] = (char)c;
    }
    out[o] = '\0';
    return changed;
}

// A measurement; failed (if not NULL) is set when the measurer reported it could not measure
// (a negative width).  A failed measure counts as 0, so the text "fits" and is drawn uncut.
static int meas(TextFitMeasure m, void *user, const char *s, bool *failed) {
    if (!s[0]) return 0;
    int w = m(user, s);
    if (w < 0 && failed) *failed = true;
    return w > 0 ? w : 0;
}

static int text_fit_impl(const char *key_in, int max_w, bool keep_end, TextFitMeasure measure, void *user,
                         char *out, bool *failed);

int text_fit(const char *key_in, int max_w, bool keep_end, TextFitMeasure measure, void *user, char *out) {
    return text_fit_impl(key_in, max_w, keep_end, measure, user, out, NULL);
}

static int text_fit_impl(const char *key_in, int max_w, bool keep_end, TextFitMeasure measure, void *user,
                         char *out, bool *failed) {
    if (max_w < 0) max_w = 0;
    // The fitter's own input cap, whatever the caller passes: at most
    // TEXT_FIT_SRC_LEN - 1 bytes, without a partial character at the end
    char key[TEXT_FIT_SRC_LEN];
    text_fit_key(key_in, key);
    const int len = (int)strlen(key);
    int width = meas(measure, user, key, failed);
    if (width <= max_w) { copy_bounded(out, TEXT_FIT_OUT_LEN, key); return width; }

    if (meas(measure, user, ellipsis, failed) > max_w) { out[0] = '\0'; return 0; }   // not even "..." fits

    // Where each unit (code point; a stray continuation byte is its own) starts
    int starts[TEXT_FIT_SRC_LEN];
    int ncp = 0;
    for (int i = 0; i < len; i++)
        if (i == 0 || !is_cont(key[i])) starts[ncp++] = i;
    starts[ncp] = len;

    // The most units kept (0 .. ncp - 1) for which the text plus the ellipsis fits
    int lo = 0, hi = ncp - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        char tmp[TEXT_FIT_OUT_LEN];
        if (keep_end) snprintf(tmp, sizeof(tmp), "%s%s", ellipsis, key + starts[ncp - mid]);
        else          snprintf(tmp, sizeof(tmp), "%.*s%s", starts[mid], key, ellipsis);
        if (meas(measure, user, tmp, failed) <= max_w) lo = mid; else hi = mid - 1;
    }
    if (keep_end) snprintf(out, TEXT_FIT_OUT_LEN, "%s%s", ellipsis, key + starts[ncp - lo]);
    else          snprintf(out, TEXT_FIT_OUT_LEN, "%.*s%s", starts[lo], key, ellipsis);
    return meas(measure, user, out, failed);
}

int text_fit_cached(TextFitCache *cache, const void *font, unsigned gen, unsigned now,
                    const char *src, int max_w, bool keep_end,
                    TextFitMeasure measure, void *user, char *out) {
    char key[TEXT_FIT_SRC_LEN];
    text_fit_key(src, key);
    if (max_w < 0) max_w = 0;

    TextFitSlot *victim = NULL;
    for (int i = 0; i < TEXT_FIT_SLOTS; i++) {
        TextFitSlot *s = &cache->slot[i];
        if (!s->used) { if (!victim || victim->used) victim = s; continue; }
        if (s->font == font && s->gen == gen && s->max_w == max_w && s->keep_end == keep_end &&
            strcmp(s->src, key) == 0) {
            s->last_used = now;
            copy_bounded(out, TEXT_FIT_OUT_LEN, s->out);
            return s->width;
        }
        if (!victim || (victim->used && s->last_used < victim->last_used)) victim = s;
    }
    // A measure that failed (a negative width) is not cached: the text comes back uncut for
    // this call and the next one measures again, so a passing failure is not remembered
    char res[TEXT_FIT_OUT_LEN];
    bool failed = false;
    const int width = text_fit_impl(key, max_w, keep_end, measure, user, res, &failed);
    copy_bounded(out, TEXT_FIT_OUT_LEN, failed ? key : res);
    if (failed) return 0;
    victim->used = true;
    victim->font = font; victim->gen = gen; victim->max_w = max_w; victim->keep_end = keep_end;
    copy_bounded(victim->src, sizeof(victim->src), key);
    victim->last_used = now;
    copy_bounded(victim->out, sizeof(victim->out), res);
    victim->width = width;
    return width;
}
