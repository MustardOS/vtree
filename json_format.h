#ifndef JSON_FORMAT_H
#define JSON_FORMAT_H

#include <stddef.h>

/* Re-indent a JSON text.  Pure C (libc only) and without state.  Only the
 * whitespace between tokens changes: strings, numbers, key order and duplicate
 * keys are copied as they are. */

/* Deepest nesting of objects and arrays accepted. */
#define JSON_FMT_MAX_DEPTH 256

typedef enum {
    JSON_FMT_OK,
    JSON_FMT_INVALID,      /* not valid JSON; err_line, err_col, err_reason say where and why */
    JSON_FMT_LIMIT,        /* too deeply nested, or the result exceeds a limit */
    JSON_FMT_NO_MEMORY
} JsonFmtStatus;

/* Limits on the result.  max_lines counts newlines + 1, as the viewer does;
 * max_line_len excludes the line ending. */
typedef struct {
    size_t max_bytes;
    int    max_lines;
    size_t max_line_len;
} JsonFmtLimits;

typedef struct {
    char       *text;          /* malloc'd, NUL-terminated; NULL unless OK; the caller frees it */
    size_t      len;           /* excluding the NUL */
    int         err_line;      /* 1-based; lines count '\n' */
    int         err_col;       /* 1-based, in code points */
    const char *err_reason;    /* static English text, for the log only */
} JsonFmtResult;

/* Format the len bytes at src, which need not be NUL-terminated and are never
 * changed.  *out is always initialised.
 *
 * The indent is that of the first indented line of src if it is one tab or 2, 4
 * or 8 spaces, otherwise 2 spaces.  Line endings are those of the first line of
 * src (CRLF or LF).  The result ends with one line ending if the whitespace
 * after the last token of src holds one, otherwise with none.  A leading UTF-8
 * byte order mark is kept; it counts towards the length of line 1 but not
 * towards an error column. */
JsonFmtStatus json_format(const char *src, size_t len, const JsonFmtLimits *lim,
                          JsonFmtResult *out);

#endif /* JSON_FORMAT_H */
