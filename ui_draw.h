#ifndef UI_DRAW_H
#define UI_DRAW_H

#include <SDL2/SDL.h>
#include "appcontext.h"
#include "flat_layout.h"
#include "hint_screens.h"

/* Shared layout metrics and drawing helpers.  Sizes follow the configured font
 * sizes and the logical screen size.  Nothing here keeps state, and nothing
 * takes ownership of what it is given. */

/* Once per frame, before anything is drawn: opens the app-wide small fonts at 72% of the
 * List, Header and Menu sizes in use (cheap when nothing changed; a change drops the glyph
 * cache, which must not happen between queued draws). */
void ui_frame_prepare(AppContext *ctx);

/* The Flat palette of the current theme, recomputed when the theme (compared by memcmp)
 * has changed since the last call.  The pointer stays valid until the next call. */
const FlatPalette *ui_flat_palette(AppContext *ctx);

/* src fitted to max_w pixels in font (see text_fit.h), copied to out (TEXT_FIT_OUT_LEN
 * bytes); returns its width.  Measures only on a cache miss; the cache is shared by the
 * whole app and keyed by the font handle and the generation of the main and small fonts. */
int ui_fit_text(AppContext *ctx, TTF_Font *font, const char *src, int max_w, bool keep_end, char *out);

/* A length designed for the 640x480 reference screen, scaled to this one: base * s
 * rounded half up, at least 1 (0 stays 0); see ui_scale_len() in ui_scale.h.  Every
 * pixel metric that is not derived from a font height goes through this. */
int ui_len(const AppContext *ctx, int base);

/* Heights of the full-width bars at the top and bottom of a page:
 * max(font px + len(12 or 16), font height + len(4)) for the header and footer fonts,
 * so a large font never overfills its bar.  The settings page uses the same
 * ui_footer_bar_h. */
int ui_header_bar_h(const AppContext *ctx);
int ui_footer_bar_h(const AppContext *ctx);

/* The outline of r, thick pixels wide drawn inside it, in colour c (opaque, or the
 * renderer's current blend mode); thick 1 is exactly SDL_RenderDrawRect.  Thick is
 * usually ui_len(ctx, 1). */
void ui_draw_border(AppContext *ctx, const SDL_Rect *r, int thick, SDL_Color c);

/* The y at which a line of text in font is drawn to be centred in the band starting
 * at band_y and band_h high: by the font's own height (the text box SDL_ttf draws),
 * or by fallback_px when there is no font.  ui_text_y_role() does the same for the
 * main font of a role (List, Header, Footer, Menu, Hex). */
int ui_text_y(TTF_Font *font, int fallback_px, int band_y, int band_h);
int ui_text_y_role(const AppContext *ctx, UiFontRole role, int band_y, int band_h);

/* A rounded rectangle filled with c, or its outline thick pixels wide drawn
 * inside r (see ui_shapes.h for the radius rules).  They use the renderer's
 * current blend mode, set the draw colour and need no allocation. */
void ui_fill_round_rect(AppContext *ctx, const SDL_Rect *r, int radius, SDL_Color c);
void ui_stroke_round_rect(AppContext *ctx, const SDL_Rect *r, int radius, int thick, SDL_Color c);

/* An arrow head filled with c (see ui_chevron_spans in ui_shapes.h), in the
 * renderer's current blend mode; needs no allocation. */
void ui_draw_chevron(AppContext *ctx, const SDL_Rect *box, int thick, bool point_right, SDL_Color c);

/* Copy an icon at the given alpha, tinted with tint if icon tinting is on.  The
 * colour mod is restored afterwards, the alpha mod is not.  Does nothing if
 * icon is NULL. */
void ui_draw_icon_tinted(AppContext *ctx, SDL_Texture *icon, const SDL_Rect *dst,
                         SDL_Color tint, Uint8 alpha);

/* ---- The key-hint line with badges (hint_markup.h, hint_line.h, hint_keys.h) ----
 * A hint is a line of markup, "{l1}{r1} Page   {y} Menu": every {token} is drawn as a key
 * badge (an outlined rounded box with the button's current label at 72% of the footer font; up
 * and down or left and right as arrow heads), text beside it.  The labels follow the bindings
 * (and --keyb key names), a segment whose button is unbound is hidden, and a line too wide
 * loses, in this order: the long labels (Start, Select become St, Sel), then whole segments from
 * the left, never the protected ones (spec.prot), and last the text of a protected one.  The layout
 * is cached: measuring happens only when the markup, value, width, fonts or labels change. */
typedef struct {
    const char *markup;         /* the translated hint line */
    const char *value;          /* the text of {val}, or NULL.  A value of 128 bytes or more (HINT_CACHE_VALUE) is not
                                 * cached: the line is measured again every frame */
    HintProtect prot;           /* which segments must stay */
    bool        warn;           /* the text in the warning colour (a confirmation) */
} HintSpec;

/* The Flat footer band (fill and hairline, even if nothing is shown) with spec's line in it, margin
 * pixels in from each side and reserve_right pixels at the right left free for the caller.  Returns the
 * y of the text. */
int ui_draw_footer_hints(AppContext *ctx, const HintSpec *spec, int margin, int screen_w, int screen_h, int reserve_right);

/* spec's line in a modal's hint band (mod.hint), in the modal colours.  Nothing if the modal has no band. */
void ui_flat_hints(AppContext *ctx, const FlatModal *mod, const HintSpec *spec);

/* The width spec's line takes whole (full labels, nothing dropped), for sizing a modal's hint band
 * (FlatModalSpec.hint_w); 0 if there is nothing to show.  Cached like the drawn line. */
int ui_hint_width(AppContext *ctx, const HintSpec *spec);

/* The Flat page header of the viewers, in the band at band_y (band_h high, view_w wide): no
 * fill, a hairline along its bottom edge, the title at the left in the accent colour (Header
 * font) and the secondary texts in the dim colour (small header font): right at the right edge,
 * centre (may be NULL) centred.  The title takes what the others leave and is cut with an
 * ellipsis; a secondary text that does not fit is cut too.  The title is shown with control
 * bytes as '?'.  The band is drawn over whatever is there; it needs no clearing. */
void ui_flat_page_header(AppContext *ctx, int band_y, int band_h, int view_w, const char *title,
                         const char *tag, const char *right, const char *centre);
/* tag (may be NULL) is drawn right after the title in the same colour (" [mod] [R/O]"): its room
 * is reserved first and it is always drawn whole (cut only if it alone is wider than the band), so
 * only the name is cut for a long file name.  The centre text is dropped if it would not fit between
 * the title and the right text. */

/* A short message just above the footer bar, Flat: the palette's toast colours, an accent
 * bar at the left, centred in the view (render.view_w/h), and cut with an ellipsis to the
 * view less its margins and keep_clear pixels at each side (room for something floating
 * at a corner, like the clipboard badge).  The text is measured through the fit cache
 * (ui_fit_text). */
void ui_flat_toast(AppContext *ctx, const char *msg, int keep_clear);

/* ---- The Flat modal (geometry in flat_layout.h) ----
 * A modal is drawn as: ui_flat_backdrop, ui_flat_modal_frame, then its contents (rows with
 * ui_flat_list_rows, texts in mod.title/body/hint), then SDL_RenderSetClipRect(rend, NULL).
 * Everything is laid out in the view really rendered (render.view_w/h), above the footer. */

/* The flat metrics for the current fonts and scale. */
void ui_flat_metrics(const AppContext *ctx, FlatMetrics *m);

/* Dim the view behind a modal (black at FLAT_BACKDROP_ALPHA).  Blend mode restored. */
void ui_flat_backdrop(AppContext *ctx);

/* The box of mod: opaque fill, border, accent stripe, and title (Header font, fitted to its
 * band) if not NULL.  It leaves the renderer's clip rectangle SET to the box (so nothing drawn
 * next escapes it): the caller must clear it with SDL_RenderSetClipRect(renderer, NULL) when
 * the modal is done, or everything drawn afterwards is clipped. */
void ui_flat_modal_frame(AppContext *ctx, const FlatModal *mod, const char *title);

/* A title in colour col in mod.title (Header font, fitted with an ellipsis), indent pixels
 * in from its left (room for an icon).  For a title in a colour other than the default
 * (ui_flat_modal_frame draws the default one). */
void ui_flat_modal_title(AppContext *ctx, const FlatModal *mod, const char *title, SDL_Color col, int indent);

/* Line idx (0 = the first) of mod's body in col: Menu font, fitted to the body's width with an
 * ellipsis.  Nothing if the line is not among the body_lines_shown. */
void ui_flat_body_line(AppContext *ctx, const FlatModal *mod, int idx, const char *text, SDL_Color col);

/* One row of a list modal. */
typedef struct {
    SDL_Texture *icon;       /* NULL for none.  If icons follow the theme it is tinted: dim, the selected
                              * row's in the accent, a disabled row's dim at alpha 80, an active or warning
                              * row's in its label colour */
    const char  *label;
    bool disabled;           /* dim label and icon (a selected disabled row still gets the selection fill) */
    bool active;             /* the current choice: the theme's marked colour (modal_warn) */
    bool warn;               /* a warning: the same colour (modal_sel_warn on the selected row) */
    bool chevron;            /* a chevron at the right end (a submenu) */
} FlatRow;

/* The window of rows[0..count) that mod shows, the one at sel highlighted (fill and accent
 * bar).  Labels are fitted to their bands through the fit cache.  count should be the count
 * the modal was laid out for. */
void ui_flat_list_rows(AppContext *ctx, const FlatModal *mod, const FlatRow *rows, int count, int sel);

/* A thin scrollbar in the right padding of area (the column its texts stop before): a track
 * and a thumb for count lines of which page are shown from top.  Nothing if all fit. */
void ui_flat_scrollbar(AppContext *ctx, const SDL_Rect *area, int count, int page, int top);

/* A progress bar in track (rounded, no border): the palette's track colour with done of total filled
 * (flat_progress_rects: clamped, total <= 0 is empty). */
void ui_flat_progress(AppContext *ctx, const SDL_Rect *track, long long done, long long total);

/* A modal holding a title and a column of count choices, the one at sel
 * highlighted: the "save before closing?" prompts.  Flat: sized to its content, centred
 * above the footer, rows windowed around sel if the screen is too short. */
void ui_draw_choice_modal(AppContext *ctx, const char *title,
                          const char *const *choices, int count, int sel);

#endif /* UI_DRAW_H */
