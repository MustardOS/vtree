#ifndef OSK_FIELD_H
#define OSK_FIELD_H

#include <stdbool.h>
#include <stddef.h>

/* The pure part of the on-screen keyboard's text field: where the caret is, how
 * wide the character under it is, where each run of text between tabs starts,
 * the scroll rule and the count's reserve.  It makes no SDL calls and keeps no
 * state, but it is not standalone: it uses utf8_next() from render.c (so it links
 * with it, and with the SDL libraries that file needs).  Text is measured
 * through a callback so the tests can use a fake font.  The drawing and the
 * cache that keeps this out of the per-frame path are in keyboard.c.
 *
 * Offsets are display pixels from the start of the text.  Tabs are shown as
 * spaces up to the next stop of OSK_FIELD_TAB_STOP columns, one column per code
 * point counted from the start of the text (as expand_tabs() in render.c does).
 * The cursor is a byte offset; for measuring only it is moved back to the start
 * of the character it is inside, so no truncated UTF-8 sequence is measured. */

#define OSK_FIELD_TAB_STOP 4
#define OSK_FIELD_MAX_RUNS 128     /* enough for 255 bytes: alternate tab and letter */

/* Width in pixels of the n bytes at s (a whole number of characters, not
 * NUL-terminated), or 0 if it cannot be measured. */
typedef int (*OskMeasureFn)(void *user, const char *s, int n);

typedef struct { int start, len, x, w; } OskRun;   /* bytes [start, start + len), at x, w wide */

typedef struct {
    int    caret_raw;              /* caret x of the (snapped) cursor */
    int    char_w;                 /* width under the caret, never below 1 */
    int    cursor;                 /* the cursor as snapped to a character start */
    int    len;                    /* bytes used: up to the first NUL */
    bool   tabbed;                 /* the text holds a tab; runs[] is filled */
    int    nruns;
    OskRun runs[OSK_FIELD_MAX_RUNS];
} OskFieldMetrics;

/* Measure buf[0..len) with the caret at byte offset cursor.  default_char_w is
 * used where nothing under the caret can be measured (end of text, a measurer
 * that returns 0).  Runs are placed one after another and a tab's spaces are
 * measured as a segment, so no prefix is re-measured per run; a run holding the
 * caret is measured twice (whole, and up to the caret).  The callers cache the
 * result, so this happens only when the text, caret or fonts change. */
void osk_field_measure(const char *buf, int len, int cursor, int default_char_w,
                       OskMeasureFn measure, void *user, OskFieldMetrics *out);

/* The new scroll offset that keeps the caret in view.  inner_w is the text
 * area's width (the field less its border and the count's reserve), inset the
 * text's left inset, margin the room kept right of the caret. */
int osk_field_scroll(int scroll, int caret_raw, int inner_w, int inset, int margin);

/* Room kept right of the caret: 2/3 of the font size, and for the overwrite
 * underline at least its own width plus the caret thickness so it is never
 * clipped. */
int osk_field_margin(int field_px, bool insert_mode, int char_w, int caret_thick);

/* The count ("len/max") is shown only if its reserve (widest count text + inset)
 * is at most a third of the field; it then takes widest + 2 * inset of the
 * field's width. */
bool osk_field_count_fits(int widest_w, int inset, int field_w);
int  osk_field_count_reserve(int widest_w, int inset);

#endif /* OSK_FIELD_H */
