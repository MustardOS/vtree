// json_format.c — re-indent JSON text (see json_format.h)
//
// One pass over the tokens with an explicit stack of the open containers; no
// document tree is built.  Every byte written goes through put() or newline(),
// which enforce the limits, so work stops as soon as one is passed.

#include "json_format.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *src;
    size_t      len;
    size_t      pos;          // next byte of src to read
    size_t      start;        // first byte after a byte order mark

    char       *buf;
    size_t      used, cap;
    size_t      max_bytes;    // below SIZE_MAX, so max_bytes + 1 is safe
    size_t      line_len;     // bytes on the line being written
    size_t      max_line_len;
    int         lines, max_lines;

    const char *indent;       // one level
    size_t      indent_len;
    bool        crlf;

    JsonFmtStatus status;     // JSON_FMT_OK until something fails
    size_t        err_pos;
    const char   *err_reason;

    char stack[JSON_FMT_MAX_DEPTH];   // the closing byte of each open container
    int  depth;
} Fmt;

static bool fail(Fmt *f, JsonFmtStatus status) {
    f->status = status;
    return false;
}

static bool invalid(Fmt *f, size_t at, const char *reason) {
    f->err_pos    = at;
    f->err_reason = reason;
    return fail(f, JSON_FMT_INVALID);
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------

// Append n bytes, keeping room for the NUL.  The buffer doubles, up to
// max_bytes + 1.
static bool append(Fmt *f, const char *s, size_t n) {
    if (n > f->max_bytes - f->used) return fail(f, JSON_FMT_LIMIT);
    size_t need = f->used + n + 1;
    if (need > f->cap) {
        size_t top = f->max_bytes + 1;
        size_t cap = f->cap ? f->cap : 256;
        while (cap < need) cap = (cap > top / 2) ? top : cap * 2;
        if (cap > top) cap = top;
        char *grown = realloc(f->buf, cap);
        if (!grown) return fail(f, JSON_FMT_NO_MEMORY);
        f->buf = grown;
        f->cap = cap;
    }
    memcpy(f->buf + f->used, s, n);
    f->used += n;
    return true;
}

// Bytes that are part of the current line (no line ending among them)
static bool put(Fmt *f, const char *s, size_t n) {
    if (n > f->max_line_len - f->line_len) return fail(f, JSON_FMT_LIMIT);
    if (!append(f, s, n)) return false;
    f->line_len += n;
    return true;
}

static bool newline(Fmt *f) {
    if (f->lines >= f->max_lines) return fail(f, JSON_FMT_LIMIT);
    if (!(f->crlf ? append(f, "\r\n", 2) : append(f, "\n", 1))) return false;
    f->lines++;
    f->line_len = 0;
    return true;
}

// A new line, indented to the current depth
static bool break_line(Fmt *f) {
    if (!newline(f)) return false;
    for (int i = 0; i < f->depth; i++)
        if (!put(f, f->indent, f->indent_len)) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Tokens
// ---------------------------------------------------------------------------

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_hex(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static void skip_space(Fmt *f) {
    while (f->pos < f->len && is_space(f->src[f->pos])) f->pos++;
}

// The next byte is c
static bool next_is(const Fmt *f, char c) {
    return f->pos < f->len && f->src[f->pos] == c;
}

// The string starting at the '"' at pos, copied byte for byte
static bool string_token(Fmt *f) {
    static const char unterminated[] = "unterminated string";
    const size_t open = f->pos;
    size_t p = open + 1;

    for (;;) {
        if (p >= f->len) return invalid(f, open, unterminated);
        unsigned char c = (unsigned char)f->src[p];
        if (c == '"') break;
        if (c < 0x20) return invalid(f, p, "control character in string");
        if (c != '\\') { p++; continue; }

        if (++p >= f->len) return invalid(f, open, unterminated);
        char e = f->src[p];
        if (e == 'u') {
            for (int i = 0; i < 4; i++) {
                if (++p >= f->len) return invalid(f, open, unterminated);
                if (!is_hex(f->src[p])) return invalid(f, p, "bad \\u escape");
            }
        } else if (e == '\0' || !strchr("\"\\/bfnrt", e)) {
            return invalid(f, p, "bad escape");
        }
        p++;
    }
    p++;   // the closing quote
    f->pos = p;
    return put(f, f->src + open, p - open);
}

// One or more digits at *p
static bool digits(Fmt *f, size_t *p) {
    if (*p >= f->len)          return invalid(f, f->len, "unexpected end of input");
    if (!is_digit(f->src[*p])) return invalid(f, *p, "digit expected");
    while (*p < f->len && is_digit(f->src[*p])) (*p)++;
    return true;
}

// The number starting at pos ('-' or a digit), copied as written.  A leading 0
// ends the integer part, so "01" is refused by what follows the number.
static bool number_token(Fmt *f) {
    const size_t first = f->pos;
    size_t p = first;

    if (f->src[p] == '-') p++;
    if (p < f->len && f->src[p] == '0') p++;
    else if (!digits(f, &p)) return false;
    if (p < f->len && f->src[p] == '.') {
        p++;
        if (!digits(f, &p)) return false;
    }
    if (p < f->len && (f->src[p] == 'e' || f->src[p] == 'E')) {
        p++;
        if (p < f->len && (f->src[p] == '+' || f->src[p] == '-')) p++;
        if (!digits(f, &p)) return false;
    }
    f->pos = p;
    return put(f, f->src + first, p - first);
}

static bool literal_token(Fmt *f, const char *word) {
    const size_t first = f->pos;
    const size_t n = strlen(word);
    for (size_t i = 0; i < n; i++) {
        if (first + i >= f->len)      return invalid(f, f->len, "unexpected end of input");
        if (f->src[first + i] != word[i]) return invalid(f, first, "unexpected token");
    }
    f->pos = first + n;
    return put(f, word, n);
}

// An object member's key and colon
static bool member_key(Fmt *f) {
    skip_space(f);
    if (f->pos >= f->len) return invalid(f, f->len, "unexpected end of input");
    if (!next_is(f, '"')) return invalid(f, f->pos, "key expected");
    if (!string_token(f)) return false;
    skip_space(f);
    if (f->pos >= f->len) return invalid(f, f->len, "unexpected end of input");
    if (!next_is(f, ':')) return invalid(f, f->pos, "':' expected");
    f->pos++;
    return put(f, ": ", 2);
}

// ---------------------------------------------------------------------------
// The document
// ---------------------------------------------------------------------------

// The single root value and everything inside it
static bool root_value(Fmt *f) {
    for (;;) {
        // A value
        skip_space(f);
        if (f->pos >= f->len) return invalid(f, f->len, "unexpected end of input");
        const char c = f->src[f->pos];
        if (c == '{' || c == '[') {
            const char close = (c == '{') ? '}' : ']';
            if (f->depth >= JSON_FMT_MAX_DEPTH) return fail(f, JSON_FMT_LIMIT);
            if (!put(f, &c, 1)) return false;
            f->pos++;
            skip_space(f);
            if (next_is(f, close)) {           // empty: closed up
                if (!put(f, &close, 1)) return false;
                f->pos++;
            } else {
                f->stack[f->depth++] = close;
                if (!break_line(f)) return false;
                if (close == '}' && !member_key(f)) return false;
                continue;                      // its first value
            }
        } else if (c == '"') {
            if (!string_token(f)) return false;
        } else if (c == '-' || is_digit(c)) {
            if (!number_token(f)) return false;
        } else if (c == 't') {
            if (!literal_token(f, "true")) return false;
        } else if (c == 'f') {
            if (!literal_token(f, "false")) return false;
        } else if (c == 'n') {
            if (!literal_token(f, "null")) return false;
        } else {
            return invalid(f, f->pos, "unexpected token");
        }

        // What follows a value: close containers until a ',' asks for the next
        for (;;) {
            if (f->depth == 0) return true;
            const char close = f->stack[f->depth - 1];
            skip_space(f);
            if (f->pos >= f->len) return invalid(f, f->len, "unexpected end of input");
            if (next_is(f, ',')) {
                if (!put(f, ",", 1)) return false;
                f->pos++;
                if (!break_line(f)) return false;
                if (close == '}' && !member_key(f)) return false;
                break;
            }
            if (!next_is(f, close))
                return invalid(f, f->pos, close == '}' ? "',' or '}' expected"
                                                       : "',' or ']' expected");
            f->depth--;
            if (!break_line(f) || !put(f, &close, 1)) return false;
            f->pos++;
        }
    }
}

// The indent of the first line that is indented and not blank, if it is one tab
// or 2, 4 or 8 spaces; otherwise 2 spaces
static void choose_indent(Fmt *f) {
    static const char spaces[] = "        ";
    f->indent     = spaces;
    f->indent_len = 2;

    size_t p = f->start;
    while (p < f->len) {
        size_t q = p;
        size_t tabs = 0;
        while (q < f->len && (f->src[q] == ' ' || f->src[q] == '\t')) {
            if (f->src[q] == '\t') tabs++;
            q++;
        }
        const size_t n = q - p;
        if (n > 0 && q < f->len && !is_space(f->src[q])) {
            if (n == 1 && tabs == 1) {
                f->indent     = "\t";
                f->indent_len = 1;
            } else if (tabs == 0 && (n == 2 || n == 4 || n == 8)) {
                f->indent_len = n;
            }
            return;
        }
        while (q < f->len && f->src[q] != '\n') q++;
        p = q + 1;
    }
}

static bool document(Fmt *f) {
    if (f->max_lines < 1) return fail(f, JSON_FMT_LIMIT);
    if (f->start > 0 && !put(f, f->src, f->start)) return false;   // the byte order mark
    f->pos = f->start;

    if (!root_value(f)) return false;

    bool ends_line = false;
    for (; f->pos < f->len; f->pos++) {
        if (!is_space(f->src[f->pos])) return invalid(f, f->pos, "text after the value");
        if (f->src[f->pos] == '\n') ends_line = true;
    }
    return !ends_line || newline(f);
}

// Line and column (in code points) of byte f->err_pos
static void locate(const Fmt *f, JsonFmtResult *out) {
    int line = 1, col = 1;
    for (size_t i = f->start; i < f->err_pos && i < f->len; i++) {
        if (f->src[i] == '\n') {
            if (line < INT32_MAX) line++;
            col = 1;
        } else if (((unsigned char)f->src[i] & 0xC0) != 0x80 && col < INT32_MAX) {
            col++;   // (a UTF-8 continuation byte is not a column of its own)
        }
    }
    out->err_line = line;
    out->err_col  = col;
}

JsonFmtStatus json_format(const char *src, size_t len, const JsonFmtLimits *lim,
                          JsonFmtResult *out) {
    memset(out, 0, sizeof(*out));

    Fmt f;
    memset(&f, 0, sizeof(f));
    f.src          = src;
    f.len          = len;
    f.start        = (len >= 3 && memcmp(src, "\xEF\xBB\xBF", 3) == 0) ? 3 : 0;
    f.max_bytes    = lim->max_bytes < SIZE_MAX ? lim->max_bytes : SIZE_MAX - 1;
    f.max_lines    = lim->max_lines;
    f.max_line_len = lim->max_line_len;
    f.lines        = 1;
    f.status       = JSON_FMT_OK;

    const char *nl = len ? memchr(src, '\n', len) : NULL;
    f.crlf = nl && nl > src && nl[-1] == '\r';
    choose_indent(&f);

    if (!document(&f)) {
        free(f.buf);
        if (f.status == JSON_FMT_INVALID) {
            locate(&f, out);
            out->err_reason = f.err_reason;
        }
        return f.status;
    }
    f.buf[f.used] = '\0';     // (a value was written, so buf exists with room for this)
    out->text = f.buf;
    out->len  = f.used;
    return JSON_FMT_OK;
}
