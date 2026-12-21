// render.c — text drawing and the glyph texture cache
#include "render.h"
#include "vtree_types.h"
#include "lang.h"
#include <string.h>

#define GLYPH_CACHE_SIZE 128

typedef struct {
    char         text[MAX_PATH];
    TTF_Font    *font;
    SDL_Color    color;
    SDL_Texture *texture;
    int          w, h;
    Uint32       last_used;
} GlyphEntry;

/* Module-internal state, deliberately not part of AppContext (restructure
 * plan, Decision 1 option B): draw_txt is the per-frame hot path and keeps a
 * context-free signature.  Callers pass fonts in.  The cache keys on the font
 * pointer (never dereferenced), so whoever closes a font used for drawing must
 * call destroy_glyph_cache(), or a new font at the same address could match old
 * entries. */
static SDL_Renderer *renderer;                     /* borrowed; set by render_init() */
static GlyphEntry    glyph_cache[GLYPH_CACHE_SIZE]; /* textures freed by destroy_glyph_cache() */
static Uint32        glyph_frame;                  /* LRU clock, also drives caret blink */

void render_init(SDL_Renderer *r) {
    renderer = r;
}

void render_next_frame(void) {
    glyph_frame++;
}

Uint32 render_frame_count(void) {
    return glyph_frame;
}

// ---------------------------------------------------------------------------
// UTF-8 and tab expansion
// ---------------------------------------------------------------------------
size_t utf8_next(const char *s, size_t i, size_t len) {
    unsigned char c = (unsigned char)s[i++];
    int more = c >= 0xFE ? 0 : c >= 0xFC ? 5 : c >= 0xF8 ? 4 :
               c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    while (more-- > 0 && i < len && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

size_t expand_tabs(char *dst, size_t dst_size, const char *src, size_t src_len) {
    if (dst_size == 0) return 0;
    size_t out = 0, col = 0;
    for (size_t i = 0; i < src_len && src[i]; col++) {
        if (src[i] == '\t') {
            size_t n = RENDER_TAB_STOP - col % RENDER_TAB_STOP;
            if (n >= dst_size - out) break;
            memset(dst + out, ' ', n);
            out += n;
            col += n - 1;     // the loop step counts the last of the n columns
            i++;
        } else {
            size_t next = utf8_next(src, i, src_len);
            if (next - i >= dst_size - out) break;
            memcpy(dst + out, src + i, next - i);
            out += next - i;
            i = next;
        }
    }
    dst[out] = '\0';
    return out;
}

// ---------------------------------------------------------------------------
// Glyph cache
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Character set: single printable ASCII characters (the on-screen keyboard's
// keys), each a white texture tinted with a colour mod, so one texture serves
// every colour.  Two fonts at a time (the key letter and the larger selected
// key letter); a third font replaces the least recently used slot.  Textures
// are made on first use.  Static like the glyph cache, and emptied with it by
// destroy_glyph_cache().
// ---------------------------------------------------------------------------
#define CHARSET_SLOTS 2
#define CHARSET_FIRST '!'
#define CHARSET_COUNT 94          /* '!' .. '~' */

typedef struct {
    TTF_Font    *font;            /* key only, never dereferenced here */
    Uint32       last_used;
    SDL_Texture *tex[CHARSET_COUNT];
    int          w[CHARSET_COUNT], h[CHARSET_COUNT];
} CharSlot;

static CharSlot charset[CHARSET_SLOTS];

static void charset_clear_slot(CharSlot *s) {
    for (int i = 0; i < CHARSET_COUNT; i++) {
        if (s->tex[i]) { SDL_DestroyTexture(s->tex[i]); s->tex[i] = NULL; }
    }
    s->font = NULL;
}

void destroy_glyph_cache(void) {
    for (int i = 0; i < GLYPH_CACHE_SIZE; i++) {
        if (glyph_cache[i].texture) { SDL_DestroyTexture(glyph_cache[i].texture); glyph_cache[i].texture = NULL; }
    }
    for (int i = 0; i < CHARSET_SLOTS; i++) charset_clear_slot(&charset[i]);
}

void draw_char_centred(TTF_Font *f, char ch, const SDL_Rect *box, SDL_Color col) {
    if (!f || ch < CHARSET_FIRST || ch >= CHARSET_FIRST + CHARSET_COUNT) return;
    int idx = ch - CHARSET_FIRST;

    CharSlot *s = NULL;
    for (int i = 0; i < CHARSET_SLOTS; i++)
        if (charset[i].font == f) { s = &charset[i]; break; }
    if (!s) {
        s = &charset[0];
        for (int i = 0; i < CHARSET_SLOTS; i++) {
            if (!charset[i].font) { s = &charset[i]; break; }
            if (charset[i].last_used < s->last_used) s = &charset[i];
        }
        charset_clear_slot(s);
        s->font = f;
    }
    s->last_used = glyph_frame;

    if (!s->tex[idx]) {
        const char str[2] = { ch, '\0' };
        const SDL_Color white = { 255, 255, 255, 255 };
        SDL_Surface *surf = TTF_RenderUTF8_Blended(f, str, white);
        if (!surf) return;                       // tried again next frame
        s->tex[idx] = SDL_CreateTextureFromSurface(renderer, surf);
        s->w[idx] = surf->w;
        s->h[idx] = surf->h;
        SDL_FreeSurface(surf);
        if (!s->tex[idx]) return;
    }
    SDL_SetTextureColorMod(s->tex[idx], col.r, col.g, col.b);
    SDL_SetTextureAlphaMod(s->tex[idx], col.a);
    SDL_Rect r = { box->x + (box->w - s->w[idx]) / 2, box->y + (box->h - s->h[idx]) / 2,
                   s->w[idx], s->h[idx] };
    SDL_RenderCopy(renderer, s->tex[idx], NULL, &r);
}

void draw_txt(TTF_Font *f, const char *txt, int x, int y, SDL_Color col) {
    if (!f || !txt || !txt[0]) return;
    for (int i = 0; i < GLYPH_CACHE_SIZE; i++) {
        GlyphEntry *e = &glyph_cache[i];
        if (!e->texture) continue;
        if (e->font == f && e->color.r == col.r && e->color.g == col.g &&
            e->color.b == col.b && e->color.a == col.a &&
            strncmp(e->text, txt, MAX_PATH - 1) == 0) {
            e->last_used = glyph_frame;
            SDL_Rect r = { x, y, e->w, e->h }; SDL_RenderCopy(renderer, e->texture, NULL, &r);
            return;
        }
    }
    SDL_Surface *surf = TTF_RenderUTF8_Blended(f, txt, col);
    if (!surf) return;
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
    int slot = 0; Uint32 oldest = UINT32_MAX;
    for (int i = 0; i < GLYPH_CACHE_SIZE; i++) {
        if (!glyph_cache[i].texture) { slot = i; oldest = 0; break; }
        if (glyph_cache[i].last_used < oldest) { oldest = glyph_cache[i].last_used; slot = i; }
    }
    if (glyph_cache[slot].texture) SDL_DestroyTexture(glyph_cache[slot].texture);
    strncpy(glyph_cache[slot].text, txt, MAX_PATH - 1); glyph_cache[slot].text[MAX_PATH - 1] = '\0';
    glyph_cache[slot].font = f; glyph_cache[slot].color = col; glyph_cache[slot].texture = tex;
    glyph_cache[slot].w = surf->w; glyph_cache[slot].h = surf->h; glyph_cache[slot].last_used = glyph_frame;
    SDL_Rect r = { x, y, surf->w, surf->h }; SDL_RenderCopy(renderer, tex, NULL, &r);
    SDL_FreeSurface(surf);
}

// ---------------------------------------------------------------------------
// draw_txt_clipped — like draw_txt but truncates to max_w pixels with "…"
// ---------------------------------------------------------------------------
void draw_txt_clipped(TTF_Font *f, const char *txt, int x, int y, int max_w, SDL_Color col) {
    if (!txt || !txt[0] || !f) return;
    int w = 0;
    TTF_SizeUTF8(f, txt, &w, NULL);
    if (w <= max_w) { draw_txt(f, txt, x, y, col); return; }
    // Walk bytes backwards to find a truncation point that fits with "…"
    int ew = 0;
    TTF_SizeUTF8(f, "\xe2\x80\xa6", &ew, NULL);  // UTF-8 ellipsis U+2026
    int avail = max_w - ew;
    if (avail <= 0) return;
    // Copy and shorten until it fits
    char buf[MAX_LANG_VAL_LEN + 4];
    strncpy(buf, txt, sizeof(buf) - 4); buf[sizeof(buf) - 4] = '\0';
    int bl = (int)strlen(buf);
    while (bl > 0) {
        // Step back one UTF-8 codepoint
        bl--;
        while (bl > 0 && (buf[bl] & 0xC0) == 0x80) bl--;
        buf[bl] = '\0';
        TTF_SizeUTF8(f, buf, &w, NULL);
        if (w <= avail) break;
    }
    // Append ellipsis
    strcat(buf, "\xe2\x80\xa6");
    draw_txt(f, buf, x, y, col);
}
