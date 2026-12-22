// text_cache.c — lookup, eviction and budget of the text texture cache
#include "text_cache.h"
#include <stdlib.h>
#include <string.h>

#ifdef TEXT_CACHE_TEST_ALLOC
void *tc_test_malloc(size_t n);
#define TC_MALLOC tc_test_malloc
#else
#define TC_MALLOC malloc
#endif

#define BUCKET_MASK (TEXT_CACHE_BUCKETS - 1)
#define VIEW_SIDE_MAX 16384        /* keeps the budget product in range */

void text_cache_init(TextCache *c, TextCacheRelease release) {
    c->release = release;
    c->budget  = TEXT_CACHE_MIN_BUDGET;
}

size_t text_cache_budget(int view_w, int view_h) {
    if (view_w <= 0 || view_h <= 0) return TEXT_CACHE_MIN_BUDGET;
    if (view_w > VIEW_SIDE_MAX) view_w = VIEW_SIDE_MAX;
    if (view_h > VIEW_SIDE_MAX) view_h = VIEW_SIDE_MAX;
    const uint64_t screens = (uint64_t)view_w * (uint64_t)view_h * 4u * 2u;
    if (screens <= TEXT_CACHE_MIN_BUDGET) return TEXT_CACHE_MIN_BUDGET;
    return screens > SIZE_MAX ? SIZE_MAX : (size_t)screens;
}

void text_cache_set_budget(TextCache *c, size_t budget) {
    c->budget = budget;
}

// FNV-1a over the text, then over the bytes of the font pointer
uint32_t text_cache_hash(const void *font, const char *text) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        h = (h ^ *p) * 16777619u;
    uintptr_t f = (uintptr_t)font;
    for (size_t i = 0; i < sizeof(f); i++, f >>= 8)
        h = (h ^ (uint32_t)(f & 0xFF)) * 16777619u;
    return h;
}

// Take entry i (index) out of the use order
static void unlink_use(TextCache *c, int i) {
    TextCacheEntry *e = &c->entry[i];
    if (e->newer) c->entry[e->newer - 1].older = e->older;
    else          c->newest = e->older;
    if (e->older) c->entry[e->older - 1].newer = e->newer;
    else          c->oldest = e->newer;
}

static void link_newest(TextCache *c, int i) {
    TextCacheEntry *e = &c->entry[i];
    e->newer = 0;
    e->older = c->newest;
    if (c->newest) c->entry[c->newest - 1].newer = i + 1;
    else           c->oldest = i + 1;
    c->newest = i + 1;
}

void *text_cache_find(TextCache *c, const void *font, const char *text, uint32_t now, int *w, int *h) {
    const uint32_t hash = text_cache_hash(font, text);
    // Ends at an empty bucket: there are always some (more buckets than slots)
    for (uint32_t b = hash & BUCKET_MASK; c->bucket[b]; b = (b + 1) & BUCKET_MASK) {
        const int i = c->bucket[b] - 1;
        TextCacheEntry *e = &c->entry[i];
        if (e->hash != hash || e->font != font || strcmp(e->text, text) != 0) continue;
        e->last_used = now;
        if (c->newest != i + 1) {
            unlink_use(c, i);
            link_newest(c, i);
        }
        *w = e->w;
        *h = e->h;
        return e->value;
    }
    return NULL;
}

// Empty the bucket holding entry i and move later members of the probe run back,
// so that no lookup stops short at the gap (no tombstones)
static void bucket_remove(TextCache *c, int i) {
    uint32_t gap = c->entry[i].hash & BUCKET_MASK;
    while (c->bucket[gap] != i + 1) gap = (gap + 1) & BUCKET_MASK;
    for (uint32_t b = (gap + 1) & BUCKET_MASK; c->bucket[b]; b = (b + 1) & BUCKET_MASK) {
        const uint32_t home = c->entry[c->bucket[b] - 1].hash & BUCKET_MASK;
        // It may move to the gap unless its home lies after the gap, up to b
        if (((b - home) & BUCKET_MASK) >= ((b - gap) & BUCKET_MASK)) {
            c->bucket[gap] = c->bucket[b];
            gap = b;
        }
    }
    c->bucket[gap] = 0;
}

static void evict(TextCache *c, int i) {
    TextCacheEntry *e = &c->entry[i];
    bucket_remove(c, i);
    unlink_use(c, i);
    c->release(e->value);
    free(e->text);
    c->bytes -= e->bytes;
    c->count--;
    e->value = NULL;
    e->text  = NULL;
    e->older = c->free_head;
    c->free_head = i + 1;
}

bool text_cache_insert(TextCache *c, const void *font, const char *text, void *value,
                       int w, int h, uint32_t now) {
    if (!value || w < 0 || h < 0) return false;

    // Copy first: on failure nothing has been evicted
    const size_t len = strlen(text) + 1;
    char *copy = TC_MALLOC(len);
    if (!copy) return false;
    memcpy(copy, text, len);

    const size_t need = (size_t)w * (size_t)h * 4;
    // The oldest entry having been used in this frame means all of them were
    while (c->oldest && c->entry[c->oldest - 1].last_used != now &&
           (c->count == TEXT_CACHE_SLOTS || need > c->budget || c->bytes > c->budget - need))
        evict(c, c->oldest - 1);
    if (c->count == TEXT_CACHE_SLOTS) {
        free(copy);
        return false;
    }

    int i;
    if (c->free_head) {
        i = c->free_head - 1;
        c->free_head = c->entry[i].older;
    } else {
        i = c->touched++;
    }
    TextCacheEntry *e = &c->entry[i];
    e->font      = font;
    e->text      = copy;
    e->hash      = text_cache_hash(font, text);
    e->value     = value;
    e->w         = w;
    e->h         = h;
    e->bytes     = need;
    e->last_used = now;
    link_newest(c, i);
    c->bytes += need;
    c->count++;

    uint32_t b = e->hash & BUCKET_MASK;
    while (c->bucket[b]) b = (b + 1) & BUCKET_MASK;
    c->bucket[b] = i + 1;
    return true;
}

void text_cache_clear(TextCache *c) {
    while (c->oldest) evict(c, c->oldest - 1);
    c->free_head = 0;
    c->touched   = 0;
}
