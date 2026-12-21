#ifndef HINT_LINE_H
#define HINT_LINE_H

#include <stdbool.h>
#include "hint_markup.h"

/* Laying a key-hint line out in a width: which segments are shown, with which labels, and
 * where every run goes.  Pure: no SDL, no state, no allocation.  The caller measures the runs
 * (badge widths, text widths) and passes them in, and draws what comes back.
 *
 * A line is a row of segments (see hint_markup.h), each a few runs: badges (key labels or
 * arrows) and text.  Fitting avail pixels, in this order:
 *   1. a segment with a badge that cannot be shown (its button is unbound, label "?" or
 *      "---") is hidden, not counted as dropped;
 *   2. the full labels; if that is too wide, the short labels (Start -> St, Select -> Sel;
 *      only the badges that have a shorter one change);
 *   3. still too wide: whole segments are dropped from the left, skipping protected ones, and
 *      the full labels come back if the kept segments fit with them;
 *   4. still too wide (only protected segments are left): the text of one protected
 *      segment is cut (the widest text run; the caller ellipsises it to cut_w).  Badges are
 *      never cut; a line of badges alone may overflow.
 * Protection is declared by the caller, not guessed from the text: protect_keys (a bit per
 * HintToken: any segment with that badge), protect_value (any segment with the live value)
 * or protect_all. */

#define HINT_DIM_MAX 16384  /* positions and the line's width are clamped to this (the same as UI_DIM_MAX) */

typedef struct {
    bool visible;       /* a token: its badge can be shown; always true for text */
    int  w_full;        /* the badge's width with its full label, or the text's width */
    int  w_short;       /* with the short label (equal to w_full where there is none) */
} HintRunInfo;

typedef struct {
    int key_gap;        /* between two badges of a segment */
    int text_gap;       /* between a badge and the text next to it */
    int seg_gap;        /* between segments */
} HintLineMetrics;

typedef struct {
    unsigned protect_keys;      /* bit (1u << HintToken) per token */
    bool     protect_value;
    bool     protect_all;
} HintProtect;

typedef struct {
    bool seg_visible[HINT_MAX_SEGS];        /* shown (not hidden, not dropped) */
    bool run_visible[HINT_MAX_RUNS];
    int  run_x[HINT_MAX_RUNS];              /* left edge of a shown run, from the line's left edge */
    int  run_w[HINT_MAX_RUNS];              /* its width (cut_w for the cut run) */
    bool short_labels;                      /* the short labels are used */
    bool overflow;                          /* even the protected segments were wider than avail */
    int  width;                             /* of the line as laid out */
    int  dropped;                           /* segments dropped for width */
    int  cut_run;                           /* the text run to cut to cut_w with an ellipsis, or -1 */
    int  cut_w;
} HintLayout;

/* m must come from hint_markup_parse(): the start and len of its text runs refer to the string that was
 * parsed and are not checked here (the layout never reads the text, only the callers' widths do).
 * info[i] describes m->runs[i].  avail below 0 counts as 0, negative widths as 0.  A markup whose
 * counts or segment ranges are out of bounds (nsegs or nruns outside 0..the maximum, or a
 * segment reaching past nruns) gives an empty layout: nothing shown, no overflow. */
void hint_line_layout(const HintMarkup *m, const HintRunInfo *info, const HintLineMetrics *met,
                      const HintProtect *prot, int avail, HintLayout *out);

/* ---- A small cache of laid-out lines ----
 * Measuring is the slow part, and a hint does not change from frame to frame, so the layouts
 * of recently drawn lines are kept (8, least recently used replaced).  A hit needs the same
 * markup, value, width, font epoch, button labels and protection.  Plain values, no allocation. */

#define HINT_CACHE_SLOTS 8
#define HINT_CACHE_TEXT 256         /* longest markup cached, with the NUL; longer is never cached */

#define HINT_LABEL_MAX 24           /* a badge label, with the NUL */
#define HINT_CACHE_VALUE 128        /* longest live value cached, with the NUL; longer is never cached */

/* Everything the layout depends on, compared exactly (no hashes): the markup, the live value
 * (NULL is not the same as ""), the width, the font epoch, the footer font size and the screen
 * scale (the gaps and badges follow them), the protection, and for every run of the markup whether
 * its badge can be shown and its full and short labels.  ok, full and short have one entry per run
 * of the parsed markup (nruns of them); entries of runs that are not button badges must be
 * false / empty, as the caller sets them.  Labels must be NUL-terminated. */
typedef struct {
    const char *text;               /* the markup */
    const char *value;              /* the live value text, or NULL */
    unsigned    epoch;              /* font generations */
    int         avail;
    int         footer_px, scale_num, scale_den;
    HintProtect prot;
    int         nruns;
    const bool *ok;
    const char (*full)[HINT_LABEL_MAX];
    const char (*shrt)[HINT_LABEL_MAX];
} HintCacheKey;

typedef struct {
    bool         used;
    unsigned     last_used;
    unsigned     epoch;
    int          avail, footer_px, scale_num, scale_den;
    HintProtect  prot;
    int          nruns;
    bool         has_value;
    char         text[HINT_CACHE_TEXT];
    char         value[HINT_CACHE_VALUE];
    bool         ok[HINT_MAX_RUNS];
    char         full[HINT_MAX_RUNS][HINT_LABEL_MAX];
    char         shrt[HINT_MAX_RUNS][HINT_LABEL_MAX];
    HintLayout   layout;
} HintCacheSlot;

typedef struct {
    HintCacheSlot slot[HINT_CACHE_SLOTS];
} HintLineCache;

/* The cached layout for key, or NULL.  now is a frame counter. */
const HintLayout *hint_cache_get(HintLineCache *c, const HintCacheKey *key, unsigned now);

/* Remember layout for key (replacing the least recently used slot).  A markup or value too long
 * for a slot, or a key with more runs than a line can have, is not remembered (and never hits). */
void hint_cache_put(HintLineCache *c, const HintCacheKey *key, const HintLayout *layout, unsigned now);

/* A 32-bit hash of s (FNV-1a) */
unsigned hint_hash(const char *s, unsigned seed);

#endif /* HINT_LINE_H */
