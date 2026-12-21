// hint_line.c — laying a key-hint line out in a width, and a small cache of the results
// (pure; see hint_line.h)
#include "hint_line.h"
#include <string.h>

static int nonneg(int v) { return v < 0 ? 0 : v; }

static bool run_is_badge(const HintRun *r) { return r->is_token && hint_token_is_badge(r->tok); }

static int run_w(const HintRunInfo *info, int i, bool short_labels) {
    if (!info[i].visible) return 0;
    return nonneg(short_labels ? info[i].w_short : info[i].w_full);
}

// The gap between two neighbouring runs of one segment
static int gap_between(const HintRun *a, const HintRun *b, const HintLineMetrics *met) {
    // text and a value written with no space between them ("0x{val}") are one word
    if (b->joined && ((a->is_token && a->tok == HT_VAL && !b->is_token) || (!a->is_token && b->is_token && b->tok == HT_VAL))) return 0;
    return (run_is_badge(a) && run_is_badge(b)) ? nonneg(met->key_gap) : nonneg(met->text_gap);
}

static long long seg_width(const HintMarkup *m, const HintRunInfo *info, const HintLineMetrics *met, int si, bool short_labels) {
    const HintSegmentRuns *s = &m->segs[si];
    long long w = 0;
    for (int j = 0; j < s->run_count; j++) {
        const int ri = s->run_first + j;
        w += run_w(info, ri, short_labels);
        if (j > 0) w += gap_between(&m->runs[ri - 1], &m->runs[ri], met);
    }
    return w;
}

static long long line_width(const HintMarkup *m, const HintRunInfo *info, const HintLineMetrics *met,
                            const bool *vis, bool short_labels) {
    long long w = 0;
    int n = 0;
    for (int si = 0; si < m->nsegs; si++) {
        if (!vis[si]) continue;
        w += seg_width(m, info, met, si, short_labels);
        if (n++ > 0) w += nonneg(met->seg_gap);
    }
    return w;
}

static bool seg_protected(const HintMarkup *m, const HintProtect *prot, int si) {
    if (prot->protect_all) return true;
    const HintSegmentRuns *s = &m->segs[si];
    for (int j = 0; j < s->run_count; j++) {
        const HintRun *r = &m->runs[s->run_first + j];
        if (!r->is_token) continue;
        if (r->tok == HT_VAL) { if (prot->protect_value) return true; }
        else if ((unsigned)r->tok < 32 && (prot->protect_keys & (1u << r->tok))) return true;
    }
    return false;
}

void hint_line_layout(const HintMarkup *m, const HintRunInfo *info, const HintLineMetrics *met,
                      const HintProtect *prot, int avail, HintLayout *out) {
    memset(out, 0, sizeof(*out));
    out->cut_run = -1;
    avail = nonneg(avail);
    // A markup that is not what hint_markup_parse makes (counts or ranges out of bounds): nothing to show
    if (m->nsegs < 0 || m->nsegs > HINT_MAX_SEGS || m->nruns < 0 || m->nruns > HINT_MAX_RUNS) return;
    for (int si = 0; si < m->nsegs; si++) {
        const HintSegmentRuns *s = &m->segs[si];
        if (s->run_first < 0 || s->run_count < 0 || s->run_first > m->nruns || s->run_count > m->nruns - s->run_first) return;
    }
    bool vis[HINT_MAX_SEGS] = { false };
    bool is_prot[HINT_MAX_SEGS] = { false };
    bool any_shorter = false;

    // 1. Hidden segments: one with a token that cannot be shown
    for (int si = 0; si < m->nsegs; si++) {
        const HintSegmentRuns *s = &m->segs[si];
        vis[si] = true;
        for (int j = 0; j < s->run_count; j++) {
            const int ri = s->run_first + j;
            if (m->runs[ri].is_token && !info[ri].visible) vis[si] = false;
        }
        is_prot[si] = seg_protected(m, prot, si);
    }
    // Short labels are only worth trying if a badge that is shown has one
    for (int si = 0; si < m->nsegs; si++) {
        if (!vis[si]) continue;
        const HintSegmentRuns *s = &m->segs[si];
        for (int j = 0; j < s->run_count; j++) {
            const int ri = s->run_first + j;
            if (run_is_badge(&m->runs[ri]) && nonneg(info[ri].w_short) < nonneg(info[ri].w_full)) any_shorter = true;
        }
    }

    // 2. Full labels, then short ones; 3. dropping segments from the left
    bool short_labels = false;
    long long total = line_width(m, info, met, vis, false);
    if (total > avail && any_shorter) {
        short_labels = true;
        total = line_width(m, info, met, vis, true);
    }
    if (total > avail) {
        for (int si = 0; si < m->nsegs && total > avail; si++) {
            if (!vis[si] || is_prot[si]) continue;
            vis[si] = false;
            out->dropped++;
            total = line_width(m, info, met, vis, short_labels);
        }
        if (short_labels) {                              // with fewer segments the full labels may fit again
            const long long full = line_width(m, info, met, vis, false);
            if (full <= avail) { short_labels = false; total = full; }
        }
    }

    // 4. Only protected segments left and still too wide: cut the widest text run
    int cut_run = -1, cut_w = 0;
    if (total > avail) {
        out->overflow = true;
        int best_w = -1;
        for (int si = 0; si < m->nsegs; si++) {
            if (!vis[si]) continue;
            const HintSegmentRuns *s = &m->segs[si];
            for (int j = 0; j < s->run_count; j++) {
                const int ri = s->run_first + j;
                if (m->runs[ri].is_token) continue;      // plain text only: never a badge, never the live value
                const int w = run_w(info, ri, short_labels);
                if (w > best_w) { best_w = w; cut_run = ri; }
            }
        }
        if (cut_run >= 0) {
            const long long excess = total - avail;
            cut_w = (int)(best_w > excess ? best_w - excess : 0);
        }
    }

    // Positions
    long long x = 0;
    int shown = 0;
    for (int si = 0; si < m->nsegs; si++) {
        out->seg_visible[si] = vis[si];
        if (!vis[si]) continue;
        if (shown++ > 0) x += nonneg(met->seg_gap);
        const HintSegmentRuns *s = &m->segs[si];
        for (int j = 0; j < s->run_count; j++) {
            const int ri = s->run_first + j;
            if (j > 0) x += gap_between(&m->runs[ri - 1], &m->runs[ri], met);
            int w = run_w(info, ri, short_labels);
            if (ri == cut_run) w = cut_w;
            out->run_visible[ri] = true;
            out->run_x[ri] = (int)(x > HINT_DIM_MAX ? HINT_DIM_MAX : x);
            out->run_w[ri] = w;
            x += w;
        }
    }
    out->short_labels = short_labels;
    out->width = (int)(x > HINT_DIM_MAX ? HINT_DIM_MAX : x);
    out->cut_run = cut_run;
    out->cut_w = cut_w;
}

// ---------------------------------------------------------------------------
// The cache
// ---------------------------------------------------------------------------
unsigned hint_hash(const char *s, unsigned seed) {
    unsigned h = seed ? seed : 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

// Can this key be held by a slot?  (A text or value that is too long, too many runs, or missing arrays: no)
static bool key_cacheable(const HintCacheKey *k) {
    if (!k->text || strlen(k->text) >= HINT_CACHE_TEXT) return false;
    if (k->value && strlen(k->value) >= HINT_CACHE_VALUE) return false;
    if (k->nruns < 0 || k->nruns > HINT_MAX_RUNS) return false;
    if (k->nruns > 0 && (!k->ok || !k->full || !k->shrt)) return false;
    return true;
}

// A label compared as a C string, at most HINT_LABEL_MAX - 1 bytes (what a slot keeps)
static bool label_equal(const char *slot_label, const char *key_label) {
    return strncmp(slot_label, key_label, HINT_LABEL_MAX - 1) == 0;
}

static bool slot_matches(const HintCacheSlot *s, const HintCacheKey *k) {
    if (!s->used || s->epoch != k->epoch || s->avail != k->avail || s->footer_px != k->footer_px ||
        s->scale_num != k->scale_num || s->scale_den != k->scale_den || s->nruns != k->nruns ||
        s->prot.protect_keys != k->prot.protect_keys || s->prot.protect_value != k->prot.protect_value ||
        s->prot.protect_all != k->prot.protect_all || s->has_value != (k->value != NULL) ||
        strcmp(s->text, k->text) != 0)
        return false;
    if (k->value && strcmp(s->value, k->value) != 0) return false;
    for (int i = 0; i < k->nruns; i++)
        if (s->ok[i] != k->ok[i] || !label_equal(s->full[i], k->full[i]) || !label_equal(s->shrt[i], k->shrt[i])) return false;
    return true;
}

const HintLayout *hint_cache_get(HintLineCache *c, const HintCacheKey *key, unsigned now) {
    if (!key_cacheable(key)) return NULL;
    for (int i = 0; i < HINT_CACHE_SLOTS; i++) {
        HintCacheSlot *s = &c->slot[i];
        if (slot_matches(s, key)) { s->last_used = now; return &s->layout; }
    }
    return NULL;
}

static void copy_label(char *dst, const char *src) {
    strncpy(dst, src, HINT_LABEL_MAX - 1);
    dst[HINT_LABEL_MAX - 1] = '\0';
}

void hint_cache_put(HintLineCache *c, const HintCacheKey *key, const HintLayout *layout, unsigned now) {
    if (!key_cacheable(key)) return;
    HintCacheSlot *victim = NULL;
    for (int i = 0; i < HINT_CACHE_SLOTS; i++) {
        HintCacheSlot *s = &c->slot[i];
        if (!s->used) { victim = s; break; }
        if (!victim || s->last_used < victim->last_used) victim = s;
    }
    memset(victim, 0, sizeof(*victim));
    victim->used = true;
    victim->last_used = now;
    victim->epoch = key->epoch;
    victim->avail = key->avail;
    victim->footer_px = key->footer_px;
    victim->scale_num = key->scale_num;
    victim->scale_den = key->scale_den;
    victim->prot = key->prot;
    victim->nruns = key->nruns;
    victim->has_value = key->value != NULL;
    strcpy(victim->text, key->text);                 // (shorter than the slot: checked above)
    if (key->value) strcpy(victim->value, key->value);
    for (int i = 0; i < key->nruns; i++) {
        victim->ok[i] = key->ok[i];
        copy_label(victim->full[i], key->full[i]);
        copy_label(victim->shrt[i], key->shrt[i]);
    }
    victim->layout = *layout;
}
