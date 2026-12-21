#ifndef CONFIG_H
#define CONFIG_H

#include "appcontext.h"

/* The configuration file and the theme presets, held in ctx->config. */

/* The version Save Config writes (ConfigVersion=).  2: the FontSize* keys are
 * "auto" or a size in pixels; a file without it is a legacy one (its font sizes
 * are migrated on load, see load_config).  The font defaults are the auto sizes
 * of ui_scale.h. */
#define CONFIG_VERSION 2

/* True if a string can be written as the value of a config.ini line: it has no
 * carriage return or line feed (which would end the line and let the rest be read
 * as another key).  save_config writes a value that fails this as empty (the path
 * keys as "/"), and logs it; callers that take new values should refuse them. */
bool config_value_is_safe(const char *value);

/* A theme's optional Accent value: "#RRGGBB" or "#RRGGBBAA", hex digits only.  A valid one is
 * stored opaque in *col (alpha 255); anything else leaves *col unchanged (the theme then falls
 * back to LinkText, see theme_accent() in vtree_types.h). */
void config_parse_accent(const char *val, SDL_Color *col);

/* Set the configuration file named with -c.  False, leaving it unset, if path is
 * empty or does not fit whole (a truncated path would name another file). */
bool config_set_file(AppContext *ctx, const char *path);

void load_config(AppContext *ctx);
bool save_config(AppContext *ctx);                       // false: not saved (logged)
void apply_theme_preset(AppContext *ctx, int idx);       // applies named_themes[idx]

#endif /* CONFIG_H */
