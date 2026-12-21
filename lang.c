#include "lang.h"
#include "fileop.h"
#include "hint_markup.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <unistd.h>

#define MAX_LANG_FILES   32
#define MAX_LANG_NAME    64

/* Module-private state with program lifetime.  It lives here, not in
 * AppContext, because tr() takes no context and only lang.c touches it; others
 * go through the accessors in lang.h.  Main thread only. */
static int  lang_file_count = 0;
static char lang_names[MAX_LANG_FILES][MAX_LANG_NAME];
static int  current_lang_idx = 0;

typedef struct { char key[MAX_LANG_KEY_LEN]; char val[MAX_LANG_VAL_LEN]; } LangEntry;
static LangEntry lang_table[MAX_LANG_KEYS];
static int       lang_entry_count = 0;

// English reference table — the trusted baseline used to validate the
// printf-specifier signatures of whatever language is active.
static LangEntry lang_baseline[MAX_LANG_KEYS];
static int       lang_baseline_count = 0;

// ---------------------------------------------------------------------------
// Build the path to the lang/ directory next to the executable.
// ---------------------------------------------------------------------------
static void get_lang_dir(char *out) {
    char exe_buf[MAX_PATH];
    ssize_t len = readlink("/proc/self/exe", exe_buf, sizeof(exe_buf) - 1);
    if (len > 0) {
        exe_buf[len] = '\0';
        char *slash = strrchr(exe_buf, '/');
        if (slash) {
            *slash = '\0';
            snprintf(out, MAX_PATH, "%s/lang", exe_buf);
            return;
        }
    }
    snprintf(out, MAX_PATH, "lang");
}

// ---------------------------------------------------------------------------
// Parse one language INI file into the flat lookup table.
// Sections are ignored — all keys are merged into one flat namespace.
// ---------------------------------------------------------------------------
static bool baseline_has_key(const char *key) {
    for (int j = 0; j < lang_baseline_count; j++)
        if (strcmp(lang_baseline[j].key, key) == 0) return true;
    return false;
}

// only_english_keys: while English is loaded, keys it does not have are ignored (a translation file
// full of unknown keys cannot push the real ones out of the table); nothing says what they would be
static void load_ini_into(const char *path, LangEntry *tbl, int *cnt, bool only_english_keys) {
    *cnt = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[LANG_LINE_BUF];
    bool logged_long = false, logged_key = false;
    for (;;) {
        // One line, read a byte at a time so that its length is known exactly (a NUL byte in it ends the text
        // of the line, as for any C string).  A line longer than the buffer is dropped whole: the rest of it
        // is discarded, and so is the part already read, so it is never read as lines of its own
        size_t n = 0;
        bool too_long = false;
        int c;
        while ((c = fgetc(f)) != EOF && c != '\n') {
            if (n < sizeof(line) - 1) line[n++] = (char)c;
            else too_long = true;
        }
        if (c == EOF && n == 0 && !too_long) break;
        line[n] = '\0';
        if (too_long) {
            if (!logged_long) vtree_log("[lang] %s: a line longer than %d bytes was ignored (logged once per file)\n", path, (int)sizeof(line) - 1);
            logged_long = true;
            continue;
        }
        // Trim a trailing carriage return
        while (n > 0 && line[n - 1] == '\r') line[--n] = '\0';

        char *t = line;
        while (*t == ' ' || *t == '\t') t++;
        if (*t == '\0' || *t == '#' || *t == '[') continue;

        char *eq = strchr(t, '=');
        if (!eq) continue;

        // The value starts after the '=' (leading blanks dropped); the key ends before it (trailing blanks
        // dropped, by index: no pointer is ever moved before the start of the line)
        char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        size_t kl = (size_t)(eq - t);
        while (kl > 0 && (t[kl - 1] == ' ' || t[kl - 1] == '\t')) kl--;
        if (kl == 0) continue;
        t[kl] = '\0';
        // A key too long for the table would be cut and could then collide with another: skipped, before any lookup
        if (kl >= MAX_LANG_KEY_LEN - 1) {
            if (!logged_key) vtree_log("[lang] %s: a key of %d bytes or more was ignored (the limit is %d; logged once per file)\n", path, MAX_LANG_KEY_LEN - 1, MAX_LANG_KEY_LEN - 2);
            logged_key = true;
            continue;
        }

        if (only_english_keys && lang_baseline_count > 0 && !baseline_has_key(t)) continue;
        // A key already in the table: the first occurrence stays (a later line cannot override it)
        bool dup = false;
        for (int j = 0; j < *cnt; j++) if (strcmp(tbl[j].key, t) == 0) { dup = true; break; }
        if (dup) continue;
        if (*cnt >= MAX_LANG_KEYS) {
            vtree_log("[lang] %s: more than %d keys; the rest is ignored\n", path, MAX_LANG_KEYS);
            break;
        }
        if (strlen(v) >= MAX_LANG_VAL_LEN)
            vtree_log("[lang] %s: the value of '%s' is longer than %d bytes and was cut\n", path, t, MAX_LANG_VAL_LEN - 1);
        copy_str(tbl[*cnt].key, t, MAX_LANG_KEY_LEN);
        copy_str(tbl[*cnt].val, v, MAX_LANG_VAL_LEN);
        (*cnt)++;
    }
    fclose(f);
}

// ---------------------------------------------------------------------------
// Format-string safety. Translations are user-supplied files yet are used as
// printf formats at 60+ call sites, so a stray %n (writes through a pointer
// arg) or a wrong specifier count/type (varargs over-read → crash / info leak)
// would be undefined behaviour. We defend once at load time, leaving the hot
// tr() path and every call site untouched.
//
// fmt_signature() rejects the constructs that are never valid in an untrusted
// format — %n, and '*' dynamic width/precision (consumes an extra arg) — and
// otherwise fills 'out' with a compact signature of the argument types a format
// consumes: one token per conversion (length-modifier + conversion letter),
// '%%' consuming nothing. Harmless flags/width/precision are ignored since they
// don't change which argument is read. Equal signatures ⇒ identical arg lists.
// ---------------------------------------------------------------------------
static bool fmt_signature(const char *s, char *out, size_t outcap) {
    size_t o = 0;
    out[0] = '\0';
    for (const char *p = s; *p; p++) {
        if (*p != '%') continue;
        p++;
        if (*p == '%') continue;                      // literal %%
        if (*p == '\0') return false;                 // trailing '%'
        while (*p && strchr("-+ 0#", *p)) p++;         // flags
        if (*p == '*') return false;                  // dynamic width → extra arg
        int digits = 0;                               // width (at most 3 digits: a huge one stalls the app)
        while (*p >= '0' && *p <= '9') { p++; digits++; }
        if (digits > 3) return false;
        if (*p == '.') {                              // precision (same limit)
            p++;
            if (*p == '*') return false;
            digits = 0;
            while (*p >= '0' && *p <= '9') { p++; digits++; }
            if (digits > 3) return false;
        }
        char lenmod[3] = {0}; int li = 0;             // length modifier (h/l/ll/…)
        while (*p && strchr("hljztL", *p) && li < 2) lenmod[li++] = *p++;
        char conv = *p;
        if (conv == '\0' || conv == 'n')           return false;   // %n never allowed
        if (!strchr("diouxXeEfFgGaAcs", conv))     return false;   // unknown conversion
        char tok[8];
        int tl = snprintf(tok, sizeof(tok), "%s%c|", lenmod, conv);
        if (tl < 0 || o + (size_t)tl >= outcap)    return false;   // too many specifiers
        memcpy(out + o, tok, (size_t)tl);
        o += (size_t)tl; out[o] = '\0';
    }
    return true;
}

// Load English once as the trusted reference (README lists English.ini as the
// required default). Validation degrades gracefully if it is missing.
static void ensure_baseline(void) {
    if (lang_baseline_count > 0) return;
    char dir[MAX_PATH]; get_lang_dir(dir);
    char path[MAX_PATH];
    snprintf(path, MAX_PATH, "%s/English.ini", dir);
    load_ini_into(path, lang_baseline, &lang_baseline_count, false);
}

// Validate every loaded translation against the English baseline:
//  - a key English has: the value is kept only if it is safe and its specifier
//    signature matches English's; otherwise the English text is used, or, if even
//    that is unsafe, the key name;
//  - a key English lacks (English loaded): only a value with no conversions at all
//    is kept, since nothing says what arguments a caller passes; else the key name;
//  - English not loaded at all: any safe value is kept (nothing to compare with),
//    an unsafe one becomes the key name.
// Then every English key the file leaves out is added with its English text (see
// below).  All fallbacks are literal-safe to format.
static void sanitize_against_baseline(void) {
    for (int i = 0; i < lang_entry_count; i++) {
        char sig_a[128];
        bool ok_a = fmt_signature(lang_table[i].val, sig_a, sizeof(sig_a));
        // The key-hint markup ({token}): a value is well formed and uses the tokens it is
        // meant to (the set English uses; order and repeats are free, so a translator may
        // reorder).  A value with no braces has the empty set.
        bool tok_ok_a = true, tok_ok_b = true;
        unsigned tok_a = 0, tok_b = 0;

        const char *base_val = NULL;
        char sig_b[128]; bool ok_b = false;
        for (int j = 0; j < lang_baseline_count; j++) {
            if (strcmp(lang_baseline[j].key, lang_table[i].key) == 0) {
                base_val = lang_baseline[j].val;
                ok_b = fmt_signature(base_val, sig_b, sizeof(sig_b));
                break;
            }
        }
        // A key named Hint_*, or one whose English value is markup, is a hint line: it is parsed in
        // full whatever it holds (a brace-free ordinary value is not parsed at all)
        const bool is_hint = strncmp(lang_table[i].key, "Hint_", 5) == 0 || (base_val && hint_markup_has_braces(base_val));
        tok_a = is_hint ? hint_markup_tokens_forced(lang_table[i].val, &tok_ok_a) : hint_markup_tokens(lang_table[i].val, &tok_ok_a);
        if (base_val) tok_b = is_hint ? hint_markup_tokens_forced(base_val, &tok_ok_b) : hint_markup_tokens(base_val, &tok_ok_b);

        if (base_val) {
            if (ok_a && ok_b && strcmp(sig_a, sig_b) == 0 && tok_ok_a && tok_ok_b && tok_a == tok_b) continue;   // matches English
            // (an English value whose own markup is malformed is not used either)
            const bool use_english = ok_b && tok_ok_b;
            const char *repl = use_english ? base_val : lang_table[i].key;
            vtree_log("[lang] '%s': format or hint-token mismatch/unsafe — falling back to %s\n",
                      lang_table[i].key, use_english ? "English" : "key");
            snprintf(lang_table[i].val, MAX_LANG_VAL_LEN, "%s", repl);
        } else if (!ok_a || !tok_ok_a || (lang_baseline_count > 0 && (sig_a[0] != '\0' || tok_a != 0))) {
            // (a hint line or a value with braces that does not parse is dropped even with no English at all)
            // No English value for this key.  If English is loaded, nothing says what
            // conversions a caller supplies, so only a value without any is accepted;
            // if English is missing altogether, a safe value is as good as any.
            vtree_log("[lang] '%s': unsafe or has conversions, no baseline — using key\n", lang_table[i].key);
            snprintf(lang_table[i].val, MAX_LANG_VAL_LEN, "%s", lang_table[i].key);
        }
    }

    // A key the language file leaves out shows the English text, so a custom or
    // older language file never shows raw key names for newer strings.  The English
    // value goes through the same format check as every other value; if it fails,
    // or the table is full (logged once), tr() still returns the key name.
    for (int j = 0; j < lang_baseline_count; j++) {
        bool present = false;
        for (int i = 0; i < lang_entry_count; i++)
            if (strcmp(lang_table[i].key, lang_baseline[j].key) == 0) { present = true; break; }
        if (present) continue;
        char sig[128];
        if (!fmt_signature(lang_baseline[j].val, sig, sizeof(sig))) continue;
        bool base_tok_ok = true;
        (void)(strncmp(lang_baseline[j].key, "Hint_", 5) == 0 ? hint_markup_tokens_forced(lang_baseline[j].val, &base_tok_ok)
                                                              : hint_markup_tokens(lang_baseline[j].val, &base_tok_ok));
        if (!base_tok_ok) continue;                               // malformed hint markup in English itself
        if (lang_entry_count >= MAX_LANG_KEYS) {
            vtree_log("[lang] table full: English fallbacks from '%s' on were not added\n", lang_baseline[j].key);
            break;
        }
        copy_str(lang_table[lang_entry_count].key, lang_baseline[j].key, MAX_LANG_KEY_LEN);
        copy_str(lang_table[lang_entry_count].val, lang_baseline[j].val, MAX_LANG_VAL_LEN);
        lang_entry_count++;
    }
}

// ---------------------------------------------------------------------------
// Parse one language INI file into the active table, then sanitize it against
// the English baseline so no untrusted format string reaches a printf call.
// ---------------------------------------------------------------------------
static void lang_load_file_path(const char *path) {
    ensure_baseline();
    load_ini_into(path, lang_table, &lang_entry_count, true);
    sanitize_against_baseline();
}

// ---------------------------------------------------------------------------
// Scan the lang/ directory and populate lang_names[].
// ---------------------------------------------------------------------------
static int lang_name_cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void scan_lang_files(void) {
    lang_file_count = 0;
    char dir_path[MAX_PATH];
    get_lang_dir(dir_path);

    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *e;
    while ((e = readdir(d)) && lang_file_count < MAX_LANG_FILES) {
        const char *n = e->d_name;
        size_t nl = strlen(n);
        if (nl < 5) continue;
        if (strcmp(n + nl - 4, ".ini") != 0) continue;
        // Strip .ini extension for display name
        int nlen = (int)(nl - 4);
        if (nlen <= 0 || nlen >= MAX_LANG_NAME) continue;
        memcpy(lang_names[lang_file_count], n, nlen);   // copy basename without ".ini"
        lang_names[lang_file_count][nlen] = '\0';
        lang_file_count++;
    }
    closedir(d);

    qsort(lang_names, lang_file_count, MAX_LANG_NAME, lang_name_cmp);
}

// ---------------------------------------------------------------------------
// Find the index of a language name in lang_names[].
// Returns 0 (first entry) if not found.
// ---------------------------------------------------------------------------
static int find_lang_idx(const char *name) {
    for (int i = 0; i < lang_file_count; i++)
        if (strcmp(lang_names[i], name) == 0) return i;
    return 0;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void lang_init(AppContext *ctx) {
    scan_lang_files();
    current_lang_idx = find_lang_idx(ctx->config.cfg.language_name);
    lang_reload(ctx);
}

void lang_reload(AppContext *ctx) {
    if (lang_file_count == 0) { lang_entry_count = 0; return; }
    char dir_path[MAX_PATH];
    get_lang_dir(dir_path);
    char file_path[MAX_PATH];
    snprintf(file_path, MAX_PATH, "%s/%s.ini", dir_path, lang_names[current_lang_idx]);
    lang_load_file_path(file_path);
    // Sync cfg.language_name to the loaded language
    char *dst = ctx->config.cfg.language_name;
    size_t dst_size = sizeof(ctx->config.cfg.language_name);
    strncpy(dst, lang_names[current_lang_idx], dst_size - 1);
    dst[dst_size - 1] = '\0';
}

int lang_count(void) {
    return lang_file_count;
}

const char *lang_name(int idx) {
    if (idx < 0 || idx >= lang_file_count) return "";
    return lang_names[idx];
}

int lang_current_index(void) {
    return current_lang_idx;
}

void lang_set_index(int idx) {
    if (idx < 0 || idx >= lang_file_count) return;
    current_lang_idx = idx;
}

const char *tr(const char *key) {
    for (int i = 0; i < lang_entry_count; i++)
        if (strcmp(lang_table[i].key, key) == 0)
            return lang_table[i].val;
    return key;  // fallback: show the key itself
}
