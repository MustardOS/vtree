// osk_field.c — the keyboard text field's pure measuring and scrolling logic
#include "osk_field.h"
#include "render.h"        /* utf8_next */
#include <string.h>

static bool is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

// Width of n bytes as the callback reports it; negative counts as unmeasurable
static int meas(OskMeasureFn m, void *user, const char *s, int n) {
    if (n <= 0) return 0;
    int w = m(user, s, n);
    return w > 0 ? w : 0;
}

// The cursor moved back to the start of the character it is inside.  Looks back
// at most 5 bytes (the longest sequence utf8_next() groups); if the byte found
// there does not actually cover the cursor (stray continuation bytes), the
// cursor already is at a group boundary and stays.
static int snap_cursor(const char *buf, int len, int cursor) {
    if (cursor >= len) return cursor;
    int c = cursor;
    for (int steps = 0; c > 0 && steps < 5 && is_cont(buf[c]); steps++) c--;
    if (c != cursor && utf8_next(buf, (size_t)c, (size_t)len) <= (size_t)cursor) return cursor;
    return c;
}

void osk_field_measure(const char *buf, int len, int cursor, int default_char_w,
                       OskMeasureFn measure, void *user, OskFieldMetrics *o) {
    memset(o, 0, sizeof(*o));
    if (len < 0) len = 0;
    const char *nul = len > 0 ? memchr(buf, '\0', (size_t)len) : NULL;
    if (nul) len = (int)(nul - buf);                  // an embedded NUL ends the text, as in drawing and expand_tabs()
    if (cursor < 0) cursor = 0;
    if (cursor > len) cursor = len;
    const int c = snap_cursor(buf, len, cursor);
    o->len = len;
    o->cursor = c;
    o->tabbed = len > 0 && memchr(buf, '\t', (size_t)len) != NULL;

    static const char spaces[OSK_FIELD_TAB_STOP] = "    ";
    int x = 0, col = 0, i = 0;
    bool caret_set = false, width_set = false;
    while (i < len) {
        if (buf[i] == '\t') {
            int n = OSK_FIELD_TAB_STOP - col % OSK_FIELD_TAB_STOP;
            int w = meas(measure, user, spaces, n);
            if (c == i) { o->caret_raw = x; caret_set = true; o->char_w = w; width_set = true; }
            x += w;
            col += n;
            i++;
            continue;
        }
        int j = i, cols = 0;
        while (j < len && buf[j] != '\t') { j = (int)utf8_next(buf, (size_t)j, (size_t)len); cols++; }
        int w = meas(measure, user, buf + i, j - i);
        if (!caret_set && c >= i && c <= j) {
            o->caret_raw = x + (c == i ? 0 : c == j ? w : meas(measure, user, buf + i, c - i));
            caret_set = true;
        }
        if (!width_set && c >= i && c < j) {
            int k = (int)utf8_next(buf, (size_t)c, (size_t)len) - c;   // the whole character
            o->char_w = meas(measure, user, buf + c, k);
            width_set = true;
        }
        if (o->tabbed && o->nruns < OSK_FIELD_MAX_RUNS) {
            OskRun *r = &o->runs[o->nruns++];
            r->start = i; r->len = j - i; r->x = x; r->w = w;
        }
        x += w;
        col += cols;
        i = j;
    }
    if (!caret_set) o->caret_raw = x;                 // at the end of the text
    if (o->char_w <= 0) o->char_w = default_char_w > 0 ? default_char_w : 1;
}

int osk_field_scroll(int scroll, int caret_raw, int inner_w, int inset, int margin) {
    int limit = inner_w - inset - margin;
    if (limit < 0) limit = 0;
    if (caret_raw - scroll > limit) scroll = caret_raw - limit;
    if (caret_raw - scroll < 0) scroll = caret_raw;
    return scroll;
}

int osk_field_margin(int field_px, bool insert_mode, int char_w, int caret_thick) {
    int a = 2 * field_px / 3;
    int b = (insert_mode ? 0 : char_w) + caret_thick;
    return a > b ? a : b;
}

bool osk_field_count_fits(int widest_w, int inset, int field_w) {
    return widest_w + inset <= field_w / 3;
}

int osk_field_count_reserve(int widest_w, int inset) {
    return widest_w + 2 * inset;
}
