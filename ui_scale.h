#ifndef UI_SCALE_H
#define UI_SCALE_H

#include <stdbool.h>
#include <stddef.h>

/* One screen scale for the whole interface, and the font sizes that follow from it.
 * Pure: no SDL, no state, no allocation, so the host tests run it without a display.
 * All arithmetic is integer, rounding half up.
 *
 * The scale is s = min(W / 640, H / 480), the screen relative to the 640x480 the
 * interface was designed on, so at 640x480 and 720x480 s = 1 and every length is
 * its base value.  A font role has an effective pixel size: "auto" (its 640x480 base
 * size times s) or an explicit override in absolute pixels.  The effective sizes are
 * what the fonts are opened at and what Settings shows. */

#define UI_REF_W 640
#define UI_REF_H 480
#define UI_DIM_MAX 16384          /* w and h are clamped to 0..this */
#define UI_LEN_MAX 10000          /* a base length is clamped to 0..this */
#define UI_FONT_PX_MIN 8
#define UI_FONT_PX_ABS_MAX 128    /* the sanity clamp of a configured size, and the top of font_max */
#define UI_FONT_RANGE_BASE 48     /* the top of the font range at 640x480 */
#define UI_FONT_AUTO 0            /* an override of 0 means auto */

/* The 640x480 base sizes of the font roles */
#define UI_BASE_LIST   18
#define UI_BASE_HEADER 18
#define UI_BASE_FOOTER 18
#define UI_BASE_MENU   18
#define UI_BASE_HEX    16

typedef enum {
    UI_FONT_LIST, UI_FONT_HEADER, UI_FONT_FOOTER, UI_FONT_MENU, UI_FONT_HEX, UI_FONT_ROLES
} UiFontRole;

typedef struct {
    int  w, h;                      /* the clamped screen size */
    int  num, den;                  /* s = num / den: (w, 640) if 3w <= 4h, else (h, 480) */
    int  font_max;                  /* the top of the font range: clamp(len(48), 8, 128) */
    int  auto_px[UI_FONT_ROLES];    /* clamp(len(base), 8, font_max) */
    int  font_px[UI_FONT_ROLES];    /* effective: auto, or the override clamped to 8..font_max */
    bool is_auto[UI_FONT_ROLES];    /* no override */
} UiScale;

/* Work out the scale for a w by h screen.  override_px[role] is the stored override
 * in pixels, 0 (UI_FONT_AUTO) for auto; NULL means every role auto. */
void ui_scale_compute(int w, int h, const int override_px[UI_FONT_ROLES], UiScale *out);

/* The small font for a font of px pixels: 72% of it (half up), at least min(9, px), at most
 * 128.  The size of the app-wide small fonts (settings_layout.c uses the same rule). */
int ui_small_px(int px);

/* True if two scales are the same in every field (the struct is not compared as bytes). */
bool ui_scale_equal(const UiScale *a, const UiScale *b);

/* A base length (pixels at 640x480) at this screen: base * s, half up, at least 1
 * for a base of 1 or more; 0 for a base of 0 or less.  base is clamped to
 * UI_LEN_MAX. */
int ui_scale_len(const UiScale *s, int base);

/* Parse the value of a FontSize* key into an override.  "auto" (any case), an empty
 * string, "0" and NULL give 0 (auto); an integer 1..7 gives 8; above 128 gives 128;
 * a number must be digits only.  Anything else (a sign, trailing text, an exponent,
 * a number too large for an int) gives 0 and *valid = false (valid may be NULL). */
int ui_font_setting_parse(const char *v, bool *valid);

/* Parse a non-negative integer that is digits only (surrounding blanks allowed)
 * and at most max.  Returns false for anything else (empty, sign, text, too large);
 * *out is then untouched. */
bool ui_parse_uint(const char *v, int max, int *out);

/* The text of an auto font size for display: the translation tmpl ("%d (auto)")
 * with its one %d token replaced by px, built without interpreting tmpl as a
 * printf format.  If tmpl does not have exactly one %d token and no other '%'
 * conversion (a "%%" is a literal %), the plain "<px> (auto)" is written instead.
 * Always NUL-terminated within cap (cap >= 1); longer text is cut. */
void ui_font_size_text(char *out, size_t cap, const char *tmpl, int px);

/* The override after pressing Left (dir -1) or Right (+1) on a font row: the
 * effective size changed by 1 and clamped to 8..font_max, and 0 (auto) if that is the
 * auto size again, so stepping back onto it restores auto. */
int ui_font_setting_step(const UiScale *s, UiFontRole r, int dir);

/* The migration of a value read from a file without ConfigVersion=2: v (an override
 * as parsed) becomes 0 (auto) if it equals a size that was shipped as a default
 * (List 18; Header 14 or 18; Footer 14 or 18; Menu 18; Hex 16), else v unchanged. */
int ui_font_legacy_migrate(UiFontRole r, int v);

#endif /* UI_SCALE_H */
