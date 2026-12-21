#ifndef TEXT_FIT_H
#define TEXT_FIT_H

#include <stdbool.h>
#include <stddef.h>

/* Fitting a text to a pixel width with an ellipsis, and a small cache of the
 * results.  Pure: no SDL, no allocation, no global state; text is measured through
 * a callback so the tests can use a fake font.  The cache is a plain struct the
 * owner embeds (the settings page keeps one in its heap state).
 *
 * All cuts are at unit boundaries.  A unit starts at a byte that is not a UTF-8
 * continuation byte; continuation bytes belong to the unit before them (even stray
 * ones), and the first byte always starts a unit.  So a cut never splits a
 * well-formed character and never reads outside the text, and invalid UTF-8 is
 * tolerated (it is only grouped oddly). */

#define TEXT_FIT_SRC_LEN 256                    /* longest source kept, with the NUL */
#define TEXT_FIT_OUT_LEN (TEXT_FIT_SRC_LEN + 4) /* room for the ellipsis */
/* 256 slots, about 540 bytes each (about 135 KB per cache; the app has one and Settings
 * one more while it is open).  128 could thrash with more than about 55 visible rows (code
 * review estimate; a row needs more than one entry).  The time cost of the slot search on the H700 is not measured; it is a linear scan of 256 entries
 * per call. */
#define TEXT_FIT_SLOTS   256

/* Width in pixels of the NUL-terminated string s, or a negative value if it cannot be
 * measured.  A failed measure counts as width 0 (the text is returned uncut) and the result
 * is not cached, so a later call measures again. */
typedef int (*TextFitMeasure)(void *user, const char *s);

/* The source as the fitter keeps it: src cut to at most TEXT_FIT_SRC_LEN - 1 bytes,
 * dropping a partial character left at the cut.  key must hold TEXT_FIT_SRC_LEN. */
void text_fit_key(const char *src, char *key);

/* key (normally from text_fit_key; longer input is cut the same way here) fitted to max_w pixels into out (TEXT_FIT_OUT_LEN bytes);
 * returns the width of out.  Text that fits is returned whole.  Otherwise it is cut
 * and "..." (U+2026) added at the end, or at the start with keep_end (paths: the
 * end is the interesting part), keeping as many code points as fit.  If not even
 * the ellipsis fits (max_w too small), out is empty and the width 0.  A measurer
 * that returns 0 for everything makes everything "fit".  max_w below 0 counts as 0. */
int text_fit(const char *key, int max_w, bool keep_end, TextFitMeasure measure, void *user, char *out);

/* src for display: every C0 control byte (0x00-0x1F, in practice 0x01-0x1F in a C string)
 * and DEL (0x7F) replaced by '?', so a file name with a newline or an escape in it cannot
 * move the text or reach the font's measuring as a control character.  Bytes of 0x80 and up
 * are left alone (UTF-8 is not validated here).  Copies at most cap - 1 bytes, cut at a
 * character start (a partial character is dropped), and terminates; cap 0 does nothing.
 * Returns true if anything was replaced or cut.  Only the display copy changes: the caller
 * keeps the real name for every operation.  out must not overlap src. */
bool text_fit_sanitise(const char *src, char *out, size_t cap);

/* Drop an incomplete UTF-8 character at the end of s, in place: what a fixed-size snprintf leaves
 * when it cuts a translated text in the middle of a character.  A complete string, and one that
 * is only stray continuation bytes, is left alone.  text_fit_sanitise and text_fit_key use it. */
void text_fit_trim_partial(char *s);

/* The same for text whose end is the interesting part (a path, shown with keep_end): if src is
 * longer than cap - 1 bytes the last cap - 1 are kept, starting at a character start, so the end
 * is what is shown.  (text_fit_sanitise keeps the start.)  Returns true if anything was replaced
 * or cut. */
bool text_fit_sanitise_tail(const char *src, char *out, size_t cap);

/* ---- The cache ---- */

typedef struct {
    bool        used;
    const void *font;                           /* key only, never dereferenced */
    unsigned    gen;                            /* font generation the entry was made for */
    int         max_w;
    bool        keep_end;
    char        src[TEXT_FIT_SRC_LEN];
    char        out[TEXT_FIT_OUT_LEN];
    int         width;
    unsigned    last_used;
} TextFitSlot;

typedef struct {
    TextFitSlot slot[TEXT_FIT_SLOTS];
} TextFitCache;

/* text_fit() through the cache.  A hit needs the same font, generation, max_w,
 * direction and (cut) source; anything else is a miss, which measures and replaces
 * an unused slot or else the least recently used one (by `now`, a frame counter).
 * The result is copied to out, so a later call cannot invalidate it. */
int text_fit_cached(TextFitCache *cache, const void *font, unsigned gen, unsigned now,
                    const char *src, int max_w, bool keep_end,
                    TextFitMeasure measure, void *user, char *out);

#endif /* TEXT_FIT_H */
