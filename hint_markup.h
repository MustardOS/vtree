#ifndef HINT_MARKUP_H
#define HINT_MARKUP_H

#include <stdbool.h>

/* The markup of a key-hint line, as it is written in the language files:
 *
 *     {l1}{r1} Page   {y} Menu   {start} Save
 *
 * Plain text and {name} tokens.  A token names a button (confirm, back, ...); the screen draws
 * it as a key badge showing whatever the button is bound to now.  Segments are separated by
 * three or more spaces; inside a segment a run of fewer spaces is only the visual space
 * between a badge and its text (the layout supplies the real gaps), so the spaces at the
 * edges of a text run are dropped.  { and } are reserved: a stray one, an empty or unknown
 * name, or a token that is not closed is malformed.
 *
 * Pure: no SDL, no state, no allocation, so the host tests run it without a display.  The
 * parsed form refers to the input string (it must outlive the HintMarkup). */

typedef enum {
    HT_CONFIRM, HT_BACK, HT_MENU, HT_MENU2, HT_MARK, HT_PGUP, HT_PGDN,     /* the configurable buttons */
    HT_X, HT_Y, HT_START, HT_SELECT, HT_L1, HT_R1,                          /* the fixed ones */
    HT_OSK_TYPE, HT_OSK_BKSP, HT_OSK_SHIFT, HT_OSK_CANCEL, HT_OSK_TOGGLE, HT_OSK_INS,   /* the keyboard's */
    HT_VAL,                                                                /* a live value (text, supplied by the caller) */
    HT_UD, HT_LR,                                                          /* drawn up/down and left/right arrows */
    HT_COUNT
} HintToken;

const char *hint_token_name(HintToken t);                       /* "confirm", ...; "" for HT_COUNT or beyond */
bool hint_token_from_name(const char *name, int len, HintToken *out);   /* the exact name, len bytes */
bool hint_token_is_badge(HintToken t);                          /* drawn as a key badge: everything but HT_VAL */
bool hint_token_is_button(HintToken t);                         /* a badge for a button (its label comes from the binding): not HT_UD, HT_LR, HT_VAL */

#define HINT_MAX_SEGS 16
#define HINT_MAX_RUNS 24

typedef struct {
    bool      is_token;
    HintToken tok;          /* if is_token */
    int       start, len;   /* of the text, if not (edges trimmed): offsets into the string that was parsed, set only by
                             * hint_markup_parse; a HintMarkup filled in any other way is not valid for reading text */
    bool      joined;       /* touches the run before it with no whitespace between (the "0x" and "{val}" of "0x{val}");
                             * the layout leaves no gap between such a text run and a {val} */
} HintRun;

typedef struct {
    int run_first, run_count;
} HintSegmentRuns;

typedef struct {
    HintRun         runs[HINT_MAX_RUNS];
    int             nruns;
    HintSegmentRuns segs[HINT_MAX_SEGS];
    int             nsegs;
} HintMarkup;

/* Parse s.  Returns false (and an empty result) if it is malformed or has more than
 * HINT_MAX_SEGS segments or HINT_MAX_RUNS runs.  NULL and "" parse to an empty result (true). */
bool hint_markup_parse(const char *s, HintMarkup *out);

/* The set of tokens a string uses, one bit per HintToken (order and repeats do not matter):
 * what a translation must have in common with English.  *ok is false if the string is
 * malformed.  A string with no braces has the empty set without being parsed (so an
 * ordinary long string is never rejected for its segment count). */
unsigned hint_markup_tokens(const char *s, bool *ok);

/* The same, but always parsed in full, brace or no brace: for a string that is a hint line whatever it
 * contains (a key named Hint_*, or one whose English value is markup).  A plain string with too many
 * segments or runs is then malformed too. */
unsigned hint_markup_tokens_forced(const char *s, bool *ok);

/* Whether s has any brace, i.e. is (meant as) markup */
bool hint_markup_has_braces(const char *s);

#endif /* HINT_MARKUP_H */
