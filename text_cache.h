#ifndef TEXT_CACHE_H
#define TEXT_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The bookkeeping of draw_txt()'s texture cache: a hashed lookup on font and full
 * text, least-recently-used eviction and a byte budget.  Pure: no SDL; a cached
 * value is an opaque pointer which the owner's callback releases.  Main thread
 * only.
 *
 * A zeroed TextCache is a valid empty one (indices are stored plus one, so that 0
 * means none). */

#define TEXT_CACHE_SLOTS      512
#define TEXT_CACHE_BUCKETS    1024   /* a power of two; twice the slots, so probe runs stay short */
#define TEXT_CACHE_MIN_BUDGET ((size_t)2 * 1024 * 1024)

typedef void (*TextCacheRelease)(void *value);

typedef struct {
    const void *font;              /* key only, never dereferenced */
    char       *text;              /* owned by the cache, allocated to its length */
    uint32_t    hash;
    void       *value;             /* owned by the cache once inserted */
    int         w, h;
    size_t      bytes;             /* w * h * 4 */
    uint32_t    last_used;         /* the frame */
    int         newer, older;      /* use order; index + 1.  older also links the free list */
} TextCacheEntry;

typedef struct {
    TextCacheEntry   entry[TEXT_CACHE_SLOTS];
    int              bucket[TEXT_CACHE_BUCKETS];   /* open addressing, linear probing; index + 1 */
    int              newest, oldest;               /* index + 1 */
    int              free_head;                    /* index + 1 */
    int              touched;                      /* entries used at least once */
    int              count;
    size_t           bytes, budget;
    TextCacheRelease release;
} TextCache;

/* c must be empty (zeroed, or after text_cache_clear). */
void text_cache_init(TextCache *c, TextCacheRelease release);

/* The budget for a view of view_w x view_h: two screens of 4-byte pixels, at
 * least TEXT_CACHE_MIN_BUDGET. */
size_t text_cache_budget(int view_w, int view_h);

/* Takes effect at the next insert. */
void text_cache_set_budget(TextCache *c, size_t budget);

uint32_t text_cache_hash(const void *font, const char *text);

/* The value for (font, text), or NULL.  A hit marks the entry used in frame `now`
 * and sets *w and *h. */
void *text_cache_find(TextCache *c, const void *font, const char *text, uint32_t now, int *w, int *h);

/* Store value (not NULL) for (font, text), which must not be in the cache; text is
 * copied.  Least recently used entries are released first while there is no free
 * slot or the budget would be passed, but never one used in frame `now`: the
 * budget is then passed instead.  Returns false, with the caller still owning
 * value, if the copy cannot be allocated or all slots were used in this frame. */
bool text_cache_insert(TextCache *c, const void *font, const char *text, void *value,
                       int w, int h, uint32_t now);

/* Release everything.  Keeps the budget and the callback. */
void text_cache_clear(TextCache *c);

#endif /* TEXT_CACHE_H */
