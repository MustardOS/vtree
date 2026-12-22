#ifndef TEXT_LINES_H
#define TEXT_LINES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The lines of a text, each as long as it needs to be: one block of characters
 * and an index of 8 bytes per line.  Pure C (libc only) and without global
 * state.
 *
 * A TextLines is empty when zeroed and holds at least one line once loaded.
 * Stored characters are never changed in place, so duplicated lines may share
 * them.  A pointer returned by text_lines_get() is valid only until the next
 * call that changes (or reserves in) the same TextLines. */

/* Most bytes the text may hold, line endings included. */
#define TEXT_LINES_MAX_BYTES ((1u << 30) - 1)

typedef struct {
    uint32_t off;            /* start in text; unused when len is 0 */
    unsigned len   : 30;     /* without the ending */
    unsigned crlf  : 1;      /* the ending is "\r\n", otherwise "\n" */
    unsigned match : 1;      /* for the caller's search; cleared on edits */
} TextLine;

typedef char text_line_is_8_bytes[sizeof(TextLine) == 8 ? 1 : -1];

typedef struct {
    char     *text;          /* non-empty lines are NUL-terminated */
    size_t    used, cap;
    TextLine *line;
    int       count, line_cap;
    size_t    all_bytes;     /* sum of len + ending over all lines */
    unsigned  gen;           /* changes on every load, edit and free; never reset */
} TextLines;

/* Split the len bytes at buf (cap bytes allocated, len < cap) into lines,
 * replacing what t held.  A '\r' directly before '\n' is part of the ending; the
 * last line, which has none, takes the previous line's.  A line ends early at a
 * NUL.  Takes ownership of the malloc'd buf only on success; on failure buf and
 * *t are untouched. */
bool        text_lines_load(TextLines *t, char *buf, size_t len, size_t cap);

void        text_lines_free(TextLines *t);                  /* safe on empty, repeatable */
const char *text_lines_get(const TextLines *t, int i);      /* "" if len 0 or out of range */
size_t      text_lines_len(const TextLines *t, int i);
size_t      text_lines_bytes(const TextLines *t);           /* size as saved */

/* Make the next text_lines_set() of at most n bytes unable to fail. */
bool        text_lines_reserve(TextLines *t, size_t n);

/* Replace line i with the n bytes at s, which must not point into t. */
bool        text_lines_set(TextLines *t, int i, const char *s, size_t n);

/* New empty line at index at (0..count), with the ending of line at - 1. */
bool        text_lines_insert_empty(TextLines *t, int at);

bool        text_lines_duplicate(TextLines *t, int i);      /* the copy goes to i + 1 */
void        text_lines_delete(TextLines *t, int i);         /* the only line becomes empty */

/* The text as saved, malloc'd (and NUL-terminated beyond *len); the caller
 * frees it.  NULL if there is no memory. */
char       *text_lines_join(const TextLines *t, size_t *len);

#endif /* TEXT_LINES_H */
