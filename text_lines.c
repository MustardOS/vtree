// text_lines.c — variable-length line storage for the text viewer
// Characters are appended to one block and lines are index entries into it; an
// edit leaves the old characters behind until the block is next rebuilt.

#include "text_lines.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

// The unit test replaces the allocator to make each allocation fail in turn
#ifdef TEXT_LINES_TEST_ALLOC
void *tl_test_malloc(size_t n);
void *tl_test_realloc(void *p, size_t n);
#define TL_MALLOC  tl_test_malloc
#define TL_REALLOC tl_test_realloc
#else
#define TL_MALLOC  malloc
#define TL_REALLOC realloc
#endif

#define TL_INDEX_SPARE 64              // free index entries after growing
#define TL_TEXT_SPARE  (64u * 1024u)   // free bytes after rebuilding the text

static size_t ending_len(const TextLine *l) { return l->crlf ? 2u : 1u; }

static bool valid_line(const TextLines *t, int i) { return i >= 0 && i < t->count; }

bool text_lines_load(TextLines *t, char *buf, size_t len, size_t cap) {
    // (- 2: the last line's ending is counted in all_bytes without being there)
    if (!buf || len >= cap || len > TEXT_LINES_MAX_BYTES - 2) return false;

    size_t count = 1;
    for (const char *p = buf; (p = memchr(p, '\n', len - (size_t)(p - buf))) != NULL; p++)
        count++;

    if (count > SIZE_MAX / sizeof(TextLine) - TL_INDEX_SPARE) return false;
    const size_t line_cap = count + TL_INDEX_SPARE;
    TextLine *line = TL_MALLOC(line_cap * sizeof(*line));
    if (!line) return false;

    // Nothing can fail from here on, so buf may now be written
    size_t start = 0, all = 0;
    for (size_t i = 0; i < count; i++) {
        char  *nl   = memchr(buf + start, '\n', len - start);
        size_t end  = nl ? (size_t)(nl - buf) : len;
        size_t stop = end;
        bool   crlf = false;
        if (nl) {
            if (end > start && buf[end - 1] == '\r') { stop--; crlf = true; }
        } else if (i > 0) {
            crlf = line[i - 1].crlf;
        }
        const char *nul = memchr(buf + start, '\0', stop - start);
        const size_t n = nul ? (size_t)(nul - (buf + start)) : stop - start;

        line[i] = (TextLine){ .off = (uint32_t)start, .len = (unsigned)n, .crlf = crlf, .match = 0 };
        all += n + (crlf ? 2u : 1u);

        buf[stop] = '\0';          // buf[len] for the last line, which len < cap allows
        if (nl) buf[end] = '\0';
        start = end + 1;
    }

    free(t->text);
    free(t->line);
    t->text      = buf;
    t->used      = len + 1;
    t->cap       = cap;
    t->line      = line;
    t->count     = (int)count;
    t->line_cap  = (int)line_cap;
    t->all_bytes = all;
    t->gen++;
    return true;
}

void text_lines_free(TextLines *t) {
    const unsigned gen = t->gen;
    free(t->text);
    free(t->line);
    memset(t, 0, sizeof(*t));
    t->gen = gen + 1;
}

const char *text_lines_get(const TextLines *t, int i) {
    if (!valid_line(t, i) || t->line[i].len == 0) return "";
    return t->text + t->line[i].off;
}

size_t text_lines_len(const TextLines *t, int i) {
    return valid_line(t, i) ? t->line[i].len : 0;
}

size_t text_lines_bytes(const TextLines *t) {
    return t->count > 0 ? t->all_bytes - ending_len(&t->line[t->count - 1]) : 0;
}

bool text_lines_reserve(TextLines *t, size_t n) {
    if (t->count < 1 || n > TEXT_LINES_MAX_BYTES) return false;
    if (t->used < t->cap && n < t->cap - t->used) return true;

    // Rebuild with the live lines only.  Their sum (len + 1 each) is at most
    // all_bytes, so the size below cannot overflow 32 bits.
    size_t live = 0;
    for (int i = 0; i < t->count; i++)
        if (t->line[i].len) live += (size_t)t->line[i].len + 1;
    const size_t cap = live + n + 1 + TL_TEXT_SPARE;
    char *text = TL_MALLOC(cap);
    if (!text) return false;

    size_t used = 0;
    for (int i = 0; i < t->count; i++) {
        TextLine *l = &t->line[i];
        if (!l->len) continue;
        memcpy(text + used, t->text + l->off, (size_t)l->len + 1);
        l->off = (uint32_t)used;
        used += (size_t)l->len + 1;
    }
    free(t->text);
    t->text = text;
    t->used = used;
    t->cap  = cap;
    return true;
}

bool text_lines_set(TextLines *t, int i, const char *s, size_t n) {
    if (!valid_line(t, i)) return false;
    const char *nul = n ? memchr(s, '\0', n) : NULL;
    if (nul) n = (size_t)(nul - s);
    if (n > TEXT_LINES_MAX_BYTES) return false;
    const size_t rest = t->all_bytes - t->line[i].len;
    if (rest > TEXT_LINES_MAX_BYTES || n > TEXT_LINES_MAX_BYTES - rest) return false;

    if (n) {
        if (!text_lines_reserve(t, n)) return false;
        memcpy(t->text + t->used, s, n);
        t->text[t->used + n] = '\0';
        t->line[i].off = (uint32_t)t->used;
        t->used += n + 1;
    }
    t->line[i].len   = (unsigned)n;
    t->line[i].match = 0;
    t->all_bytes = rest + n;
    t->gen++;
    return true;
}

// Room in the index for one more line
static bool index_room(TextLines *t) {
    if (t->count < t->line_cap) return true;
    const size_t cap = (size_t)t->count + (size_t)t->count / 8 + TL_INDEX_SPARE;
    if (cap > INT_MAX || cap > SIZE_MAX / sizeof(TextLine)) return false;
    TextLine *line = TL_REALLOC(t->line, cap * sizeof(*line));
    if (!line) return false;
    t->line     = line;
    t->line_cap = (int)cap;
    return true;
}

// Put l at index at (0..count)
static bool insert_line(TextLines *t, int at, TextLine l) {
    const size_t add = (size_t)l.len + ending_len(&l);
    if (t->all_bytes > TEXT_LINES_MAX_BYTES || add > TEXT_LINES_MAX_BYTES - t->all_bytes) return false;
    if (!index_room(t)) return false;
    memmove(t->line + at + 1, t->line + at, (size_t)(t->count - at) * sizeof(*t->line));
    l.match = 0;
    t->line[at] = l;
    t->count++;
    t->all_bytes += add;
    t->gen++;
    return true;
}

bool text_lines_insert_empty(TextLines *t, int at) {
    if (t->count < 1 || at < 0 || at > t->count) return false;
    return insert_line(t, at, (TextLine){ .off = 0, .len = 0, .crlf = t->line[at > 0 ? at - 1 : 0].crlf });
}

bool text_lines_duplicate(TextLines *t, int i) {
    if (!valid_line(t, i)) return false;
    return insert_line(t, i + 1, t->line[i]);
}

void text_lines_delete(TextLines *t, int i) {
    if (!valid_line(t, i)) return;
    TextLine *l = &t->line[i];
    if (t->count == 1) {
        t->all_bytes -= l->len;
        l->len   = 0;
        l->match = 0;
    } else {
        t->all_bytes -= (size_t)l->len + ending_len(l);
        memmove(l, l + 1, (size_t)(t->count - i - 1) * sizeof(*l));
        t->count--;
    }
    t->gen++;
}

char *text_lines_join(const TextLines *t, size_t *len) {
    const size_t total = text_lines_bytes(t);
    char *out = TL_MALLOC(total + 1);
    if (!out) return NULL;
    char *p = out;
    for (int i = 0; i < t->count; i++) {
        const TextLine *l = &t->line[i];
        if (l->len) {
            memcpy(p, t->text + l->off, l->len);
            p += l->len;
        }
        if (i < t->count - 1) {
            if (l->crlf) *p++ = '\r';
            *p++ = '\n';
        }
    }
    *p = '\0';
    *len = total;
    return out;
}
