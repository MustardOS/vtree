// hint_markup.c — parsing the {token} markup of key-hint lines (pure; see hint_markup.h)
#include "hint_markup.h"
#include <string.h>

static const char *const token_names[HT_COUNT] = {
    [HT_CONFIRM] = "confirm", [HT_BACK] = "back", [HT_MENU] = "menu", [HT_MENU2] = "menu2", [HT_MARK] = "mark",
    [HT_PGUP] = "pgup", [HT_PGDN] = "pgdn", [HT_X] = "x", [HT_Y] = "y", [HT_START] = "start", [HT_SELECT] = "select",
    [HT_L1] = "l1", [HT_R1] = "r1", [HT_OSK_TYPE] = "osk_type", [HT_OSK_BKSP] = "osk_bksp", [HT_OSK_SHIFT] = "osk_shift",
    [HT_OSK_CANCEL] = "osk_cancel", [HT_OSK_TOGGLE] = "osk_toggle", [HT_OSK_INS] = "osk_ins", [HT_VAL] = "val",
    [HT_UD] = "ud", [HT_LR] = "lr",
};

const char *hint_token_name(HintToken t) {
    return ((int)t >= 0 && t < HT_COUNT) ? token_names[t] : "";
}

bool hint_token_from_name(const char *name, int len, HintToken *out) {
    if (!name || len <= 0) return false;
    for (int t = 0; t < HT_COUNT; t++) {
        if ((int)strlen(token_names[t]) == len && strncmp(token_names[t], name, (size_t)len) == 0) {
            if (out) *out = (HintToken)t;
            return true;
        }
    }
    return false;
}

bool hint_token_is_badge(HintToken t) { return t != HT_VAL && t < HT_COUNT; }
bool hint_token_is_button(HintToken t) { return t != HT_VAL && t != HT_UD && t != HT_LR && t < HT_COUNT; }

// Add a text run [start, end) with its edge spaces dropped (nothing if only spaces are left)
static bool add_text(HintMarkup *m, const char *s, int start, int end, int *seg_runs) {
    // (joined: the text starts right after a token's close brace, with no space)
    const bool joined = start > 0 && s[start - 1] == '}' && start < end && s[start] != ' ';
    while (start < end && s[start] == ' ') start++;
    while (end > start && s[end - 1] == ' ') end--;
    if (end <= start) return true;
    if (m->nruns >= HINT_MAX_RUNS) return false;
    m->runs[m->nruns++] = (HintRun){ false, HT_COUNT, start, end - start, joined };
    (*seg_runs)++;
    return true;
}

// Close the segment that has seg_runs runs ending at the current run count
static bool close_segment(HintMarkup *m, int *seg_runs) {
    if (*seg_runs == 0) return true;
    if (m->nsegs >= HINT_MAX_SEGS) return false;
    m->segs[m->nsegs++] = (HintSegmentRuns){ m->nruns - *seg_runs, *seg_runs };
    *seg_runs = 0;
    return true;
}

bool hint_markup_parse(const char *s, HintMarkup *m) {
    m->nruns = 0;
    m->nsegs = 0;
    if (!s) return true;
    const int n = (int)strlen(s);
    int seg_runs = 0, text_start = 0, i = 0;
    while (i < n) {
        const char c = s[i];
        if (c == '}') goto bad;                                    // a stray close
        if (c == '{') {
            const int close = i + 1;
            int j = close;
            while (j < n && s[j] != '}' && s[j] != '{' && s[j] != ' ') j++;
            if (j >= n || s[j] != '}') goto bad;                   // not closed, nested, or a space inside
            HintToken tok;
            if (!hint_token_from_name(s + close, j - close, &tok)) goto bad;     // empty or unknown
            if (!add_text(m, s, text_start, i, &seg_runs)) goto bad;
            if (m->nruns >= HINT_MAX_RUNS) goto bad;
            m->runs[m->nruns++] = (HintRun){ true, tok, 0, 0, i > 0 && s[i - 1] != ' ' };
            seg_runs++;
            i = j + 1;
            text_start = i;
            continue;
        }
        if (c == ' ') {                                            // a run of three or more spaces ends the segment
            int j = i;
            while (j < n && s[j] == ' ') j++;
            if (j - i >= 3) {
                if (!add_text(m, s, text_start, i, &seg_runs)) goto bad;
                if (!close_segment(m, &seg_runs)) goto bad;
                text_start = j;
            }
            i = j;
            continue;
        }
        i++;
    }
    if (!add_text(m, s, text_start, n, &seg_runs)) goto bad;
    if (!close_segment(m, &seg_runs)) goto bad;
    return true;
bad:
    m->nruns = 0;
    m->nsegs = 0;
    return false;
}

bool hint_markup_has_braces(const char *s) {
    return s && (strchr(s, '{') || strchr(s, '}'));
}

unsigned hint_markup_tokens(const char *s, bool *ok) {
    if (ok) *ok = true;
    if (!hint_markup_has_braces(s)) return 0;
    return hint_markup_tokens_forced(s, ok);
}

unsigned hint_markup_tokens_forced(const char *s, bool *ok) {
    if (ok) *ok = true;
    HintMarkup m;
    if (!hint_markup_parse(s, &m)) { if (ok) *ok = false; return 0; }
    unsigned set = 0;
    for (int i = 0; i < m.nruns; i++)
        if (m.runs[i].is_token) set |= 1u << m.runs[i].tok;
    return set;
}
