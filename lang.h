#ifndef LANG_H
#define LANG_H

#include "appcontext.h"

/* Longest translated string, including the NUL. */
#define MAX_LANG_VAL_LEN 256

/* Longest key, including the NUL.  A key of MAX_LANG_KEY_LEN - 1 bytes or more is skipped (and logged) by the loader. */
#define MAX_LANG_KEY_LEN 64

/* The loader's line buffer, including the NUL: a line longer than LANG_LINE_BUF - 1 bytes is dropped whole.  One
 * definition, shared with tests/lang_test.c and its boundary cases. */
#define LANG_LINE_BUF (MAX_LANG_VAL_LEN + MAX_LANG_KEY_LEN + 4)

/* The most keys a language table holds (English included).  English.ini must stay well below it
 * (tests/lang_test.c keeps it at MAX_LANG_KEYS - 50 or fewer): a translation only needs the keys
 * English has, and the English fallbacks of a short file must fit beside its own keys. */
#define MAX_LANG_KEYS 400

void       lang_init(AppContext *ctx);
void        lang_reload(AppContext *ctx);
const char *tr(const char *key);

/* The languages found in lang/ by lang_init(), sorted by name, and the one
 * selected.  The list and the index are private to lang.c. */
int         lang_count(void);

/* The name of language idx (its file name without ".ini"), borrowed; "" if idx
 * is not in the list. */
const char *lang_name(int idx);

int         lang_current_index(void);

/* Select a language by index; an index not in the list is ignored.  Its strings
 * are not loaded until lang_reload(). */
void        lang_set_index(int idx);

#endif
