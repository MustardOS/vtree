#ifndef RENDER_H
#define RENDER_H

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stddef.h>

/* Display-only tab handling: tab stops are every RENDER_TAB_STOP columns, one
 * column per code point, counted from the start of the string. */
#define RENDER_TAB_STOP 4

/* Offset of the code point after the one at s[i], never beyond len.
 * Requires i < len.  Groups bytes as SDL_ttf's decoder does. */
size_t utf8_next(const char *s, size_t i, size_t len);

/* Copy src[0..src_len) (or up to a NUL) to dst with each tab replaced by
 * spaces up to the next tab stop.  dst is always NUL-terminated if dst_size > 0
 * and is cut at a code point boundary if it is too small; src_len *
 * RENDER_TAB_STOP + 1 bytes is always enough.  Returns the length written.
 * src and dst must not overlap. */
size_t expand_tabs(char *dst, size_t dst_size, const char *src, size_t src_len);

/* End (offset in s) of the run of source bytes from i that fills cols display
 * columns, counted as expand_tabs() does, or len.  cols is a multiple of
 * RENDER_TAB_STOP; runs taken one after another from offset 0 therefore start on
 * tab stops, and expanding each gives the pieces of the expansion of the whole. */
size_t tab_chunk_end(const char *s, size_t i, size_t len, int cols);

/* Text rendering with a per-string texture cache (text_cache.h), keyed on font and
 * text; the colour is applied when drawing. */

/* Call once, immediately after the renderer is created.  The renderer is
 * borrowed: the caller keeps ownership and must call destroy_glyph_cache()
 * before destroying it. */
void   render_init(SDL_Renderer *renderer);

/* The logical size rendered; it sets the cache's byte budget.  Call after
 * render_init() and whenever the size changes. */
void   render_set_view_size(int view_w, int view_h);

/* Advance the frame counter (once per frame drawn). */
void   render_next_frame(void);
Uint32 render_frame_count(void);

/* draw_txt() cache figures: hits and misses since start (they may wrap) and the
 * pixel bytes of the textures held now, at 4 bytes per pixel. */
void render_cache_stats(unsigned *hits, unsigned *misses, size_t *bytes);

/* Drops the glyph cache and the single-character textures.  Call it whenever a
 * font used for drawing is closed. */
void destroy_glyph_cache(void);

/* One printable ASCII character (not the space) centred in box, from a white
 * texture tinted with col.  Meant for the keyboard keys: two fonts at a time are
 * kept (the least recently used is replaced), so the keys do not crowd the
 * shared text cache.  Draws nothing for NULL f or other characters. */
void draw_char_centred(TTF_Font *f, char ch, const SDL_Rect *box, SDL_Color col);

void draw_txt(TTF_Font *f, const char *txt, int x, int y, SDL_Color col);
void draw_txt_clipped(TTF_Font *f, const char *txt, int x, int y, int max_w, SDL_Color col);

#endif /* RENDER_H */
