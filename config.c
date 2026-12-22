/* realpath() is an XSI function: -D_POSIX_C_SOURCE alone does not declare it.
 * Must precede every #include. */
#define _XOPEN_SOURCE 700

#include "config.h"
#include "fileop.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

// ---------------------------------------------------------------------------
// Named-theme table  (loaded from config.ini / theme.ini at runtime)
// The table is held in ctx->config (AppConfigState).
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Built-in fallback (Dark) — used if no themes are found in any config file
// ---------------------------------------------------------------------------
static const Theme dark_fallback = {
    {25,  25,  25,  255}, // bg
    {30,  30,  45,  255}, // alt_bg
    {45,  45,  45,  255}, // header_bg
    {200, 200, 200, 255}, // text
    {100, 100, 100, 255}, // text_disabled
    {95,  200, 200, 255}, // link
    {50,  100, 150, 255}, // highlight_bg
    {255, 255, 255, 255}, // highlight_text
    {255, 215, 0,   255}, // marked
    {30,  30,  40,  240}, // menu_bg
    {100, 100, 100, 255}, // menu_border
    // hex viewer byte-category colours
    {80,  80,  80,  255}, // hex_zero   — dim gray
    {200, 180, 60,  255}, // hex_ctrl   — yellow
    {80,  80,  160, 255}, // hex_space  — blue-gray
    {180, 60,  180, 255}, // hex_punct  — magenta
    {80,  200, 80,  255}, // hex_digit  — green
    {80,  120, 220, 255}, // hex_letter — blue
    {220, 100, 100, 255}, // hex_high   — red
    {80,  220, 80,  255}, // hex_full   — bright green
    {0,   0,   0,   0},   // accent     — not set: LinkText is the accent
};

// apply named_themes[idx] as the active theme
void apply_theme_preset(AppContext *ctx, int idx) {
    if (idx < 0 || idx >= ctx->config.named_theme_count) return;
    ctx->config.current_named_theme = idx;
    ctx->config.cfg.theme = ctx->config.named_themes[idx].colors;
}

// Apply "Dark" by name if present, otherwise the first available theme.
// Used when no ActiveTheme is specified — readdir order is not alphabetical,
// so apply_theme_preset(0) would pick a random theme.
static void apply_default_theme(AppContext *ctx) {
    for (int i = 0; i < ctx->config.named_theme_count; i++) {
        if (strcmp(ctx->config.named_themes[i].name, "Dark") == 0) {
            apply_theme_preset(ctx, i);
            return;
        }
    }
    if (ctx->config.named_theme_count > 0)
        apply_theme_preset(ctx, 0);
}

// ---------------------------------------------------------------------------
// Shared path helper: resolves a sibling file next to the executable via
// /proc/self/exe; falls back to CWD filename if that fails.
// ---------------------------------------------------------------------------
static void get_sibling_path(const char *filename, char *out) {
    strncpy(out, filename, MAX_PATH - 1);
    out[MAX_PATH - 1] = '\0';
    char exe_buf[MAX_PATH];
    ssize_t len = readlink("/proc/self/exe", exe_buf, sizeof(exe_buf) - 1);
    if (len > 0) {
        exe_buf[len] = '\0';
        char *slash = strrchr(exe_buf, '/');
        if (slash) {
            *slash = '\0';
            snprintf(out, MAX_PATH, "%s/%s", exe_buf, filename);
        }
    }
}

// Convenience wrapper for the primary config file
static void get_config_path(AppContext *ctx, char *out) {
  if (access(ctx->config.configfile, F_OK) == 0) {
    strncpy(out, ctx->config.configfile, MAX_PATH - 1);
    out[MAX_PATH - 1] = '\0';
  } else {
    get_sibling_path("config.ini", out);
  }
  vtree_log("Using configuration file: %s\n", out);
}

// ---------------------------------------------------------------------------
// Helper: #RRGGBB or #RRGGBBAA → SDL_Color
// ---------------------------------------------------------------------------
static void parse_color(const char *val, SDL_Color *col) {
    if (val[0] != '#') return;
    unsigned long hex = strtoul(val + 1, NULL, 16);
    size_t len = strlen(val + 1);
    if (len <= 6) {
        col->r = (hex >> 16) & 0xFF;
        col->g = (hex >> 8)  & 0xFF;
        col->b =  hex        & 0xFF;
        col->a = 255;
    } else {
        col->r = (hex >> 24) & 0xFF;
        col->g = (hex >> 16) & 0xFF;
        col->b = (hex >> 8)  & 0xFF;
        col->a =  hex        & 0xFF;
    }
}


// The optional Accent key: "#RRGGBB" or "#RRGGBBAA" with only hex digits.  Anything else
// (no '#', a wrong length, a stray character) is ignored and leaves the accent unset, so
// the theme falls back to LinkText; the other colour keys read such a value as black, but
// an accent that quietly became black would be worse than none.  The alpha of the result is
// 255: the accent is opaque (alpha 0 is how "not set" is stored).
void config_parse_accent(const char *val, SDL_Color *col) {
    if (val[0] != '#') return;
    const size_t len = strlen(val + 1);
    if (len != 6 && len != 8) return;
    for (size_t i = 1; i <= len; i++)
        if (!isxdigit((unsigned char)val[i])) return;
    SDL_Color c = { 0, 0, 0, 255 };
    parse_color(val, &c);
    c.a = 255;
    *col = c;
}

// ---------------------------------------------------------------------------
// Parse a color key=value pair into the given Theme struct.
// Returns true if the key was recognised.
// ---------------------------------------------------------------------------
static bool parse_theme_color(const char *k, const char *v, Theme *t) {
    if      (strcmp(k, "Bg")           == 0) { parse_color(v, &t->bg);           return true; }
    else if (strcmp(k, "AltBg")        == 0) { parse_color(v, &t->alt_bg);        return true; }
    else if (strcmp(k, "HeaderBg")     == 0) { parse_color(v, &t->header_bg);     return true; }
    else if (strcmp(k, "Text")         == 0) { parse_color(v, &t->text);          return true; }
    else if (strcmp(k, "TextDisabled") == 0) { parse_color(v, &t->text_disabled); return true; }
    else if (strcmp(k, "LinkText")     == 0) { parse_color(v, &t->link);          return true; }
    else if (strcmp(k, "HighlightBg")   == 0) { parse_color(v, &t->highlight_bg);   return true; }
    else if (strcmp(k, "HighlightText") == 0) { parse_color(v, &t->highlight_text); return true; }
    else if (strcmp(k, "MarkedText")    == 0) { parse_color(v, &t->marked);         return true; }
    else if (strcmp(k, "MenuBg")       == 0) { parse_color(v, &t->menu_bg);       return true; }
    else if (strcmp(k, "MenuBorder")   == 0) { parse_color(v, &t->menu_border);   return true; }
    // Hex-viewer byte-category colours (all optional)
    else if (strcmp(k, "HexZero")      == 0) { parse_color(v, &t->hex_zero);      return true; }
    else if (strcmp(k, "HexCtrl")      == 0) { parse_color(v, &t->hex_ctrl);      return true; }
    else if (strcmp(k, "HexSpace")     == 0) { parse_color(v, &t->hex_space);     return true; }
    else if (strcmp(k, "HexPunct")     == 0) { parse_color(v, &t->hex_punct);     return true; }
    else if (strcmp(k, "HexDigit")     == 0) { parse_color(v, &t->hex_digit);     return true; }
    else if (strcmp(k, "HexLetter")    == 0) { parse_color(v, &t->hex_letter);    return true; }
    else if (strcmp(k, "HexHigh")      == 0) { parse_color(v, &t->hex_high);      return true; }
    else if (strcmp(k, "HexFull")      == 0) { parse_color(v, &t->hex_full);      return true; }
    else if (strcmp(k, "Accent")       == 0) { config_parse_accent(v, &t->accent); return true; }
    return false;
}

// ---------------------------------------------------------------------------
// Load named themes from an open FILE*.
// Sections named [Theme] (anonymous) or [Theme.SomeName] define presets.
// Each new section header starts a new named theme entry.
// Call with a NULL file to skip safely.
// ---------------------------------------------------------------------------
// Room for a MAX_PATH path value plus its key; a longer line is skipped whole.  One
// size for the settings and theme parsers.
#define CONFIG_LINE_MAX (MAX_PATH + 128)
static bool read_line(FILE *f, char *buf, size_t cap, bool *too_long);

static void load_themes_from_file(AppContext *ctx, FILE *f) {
    if (!f) return;

    char line[CONFIG_LINE_MAX];
    int  cur = -1;   // index into named_themes[] currently being filled
    bool too_long;

    while (read_line(f, line, sizeof(line), &too_long)) {
        // An over-long line is skipped whole.  It may have been a section header, so
        // what follows must not be filled into the section before it.
        if (too_long) { cur = -1; continue; }
        char *t = trim(line);
        if (t[0] == '\0' || t[0] == '#') continue;

        if (t[0] == '[') {
            // Section header
            char *close = strchr(t, ']');
            if (!close) { cur = -1; continue; }      // a damaged header: what follows is not its section
            *close = '\0';
            char *section = t + 1;

            if (strncmp(section, "Theme", 5) == 0) {
                if (ctx->config.named_theme_count >= MAX_NAMED_THEMES) { cur = -1; continue; }

                // Derive display name first so we can check for duplicates
                char tname[MAX_THEME_NAME];
                if (section[5] == '.') {
                    strncpy(tname, section + 6, MAX_THEME_NAME - 1);
                    tname[MAX_THEME_NAME - 1] = '\0';
                } else {
                    strncpy(tname, "Theme", MAX_THEME_NAME - 1);
                }

                // Skip if a theme with this name was already loaded (e.g. from config.ini)
                bool dup = false;
                for (int i = 0; i < ctx->config.named_theme_count; i++) {
                    if (strcmp(ctx->config.named_themes[i].name, tname) == 0) { dup = true; break; }
                }
                if (dup) { cur = -1; continue; }

                cur = ctx->config.named_theme_count++;
                copy_str(ctx->config.named_themes[cur].name, tname, sizeof(ctx->config.named_themes[cur].name));
                // Initialise with dark fallback so partial definitions still work
                ctx->config.named_themes[cur].colors = dark_fallback;
            } else {
                cur = -1;  // non-theme section, stop filling
            }
            continue;
        }

        if (cur < 0) continue;

        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim(t);
        char *v = trim(eq + 1);
        parse_theme_color(k, v, &ctx->config.named_themes[cur].colors);
    }
}

// ---------------------------------------------------------------------------
// Load all *.ini files from a directory as theme files.
// ---------------------------------------------------------------------------
static void load_themes_from_dir(AppContext *ctx, const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *entry;
    while ((entry = readdir(d)) != NULL) {
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (len < 5 || strcmp(name + len - 4, ".ini") != 0) continue;
        char path[MAX_PATH];
        snprintf(path, MAX_PATH, "%s/%s", dir_path, name);
        FILE *f = fopen(path, "r");
        if (f) { load_themes_from_file(ctx, f); fclose(f); }
    }
    closedir(d);
}

bool config_value_is_safe(const char *value) {
    return value && !strchr(value, '\n') && !strchr(value, '\r');
}

bool config_set_file(AppContext *ctx, const char *path) {
    if (!path || !path[0] || strlen(path) >= sizeof(ctx->config.configfile)) return false;
    memcpy(ctx->config.configfile, path, strlen(path) + 1);
    return true;
}

// Write "key=value\n"; a value that cannot be a one-line value is replaced by fallback
// (and logged), so that it can never start another line of the file.
static void put_value(FILE *f, const char *key, const char *value, const char *fallback) {
    if (!config_value_is_safe(value)) {
        vtree_log("[config] %s has a line break in its value; writing '%s' instead\n", key, fallback);
        value = fallback;
    }
    fprintf(f, "%s=%s\n", key, value);
}

// Read one line into buf (cap bytes).  Returns false at the end of the file.  A line
// longer than the buffer is read to its end and reported through *too_long, so that
// the caller can skip it: the rest of it must never be taken for a line of its own.
// The line end is found character by character, so a NUL byte inside a line only
// ends its text (the C string), never makes the following line be skipped.  A line
// of exactly cap - 1 characters is complete.  The newline is not stored.
static bool read_line(FILE *f, char *buf, size_t cap, bool *too_long) {
    size_t n = 0;
    int c;
    *too_long = false;
    if (cap == 0) return false;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (n + 1 < cap) buf[n++] = (char)c;
        else *too_long = true;                        // keep reading to the end of the line
    }
    buf[n] = '\0';
    return !(c == EOF && n == 0 && !*too_long);
}

// A FontSize* value: auto or a pixel size (see ui_font_setting_parse).  An invalid
// value is logged and becomes auto.
static void parse_font_size(const char *key, const char *value, int *override_px) {
    bool valid = true;
    int v = ui_font_setting_parse(value, &valid);
    if (!valid) vtree_log("[config] %s=%s is not a font size; using auto\n", key, value);
    *override_px = v;
}

// ---------------------------------------------------------------------------
void load_config(AppContext *ctx) {
    // ── Defaults ─────────────────────────────────────────────────────────────
    // Auto-detect display resolution first; config.ini ScreenWidth/Height override if > 0
    {
        SDL_DisplayMode dm;
        ctx->config.cfg.detected_w = ctx->config.cfg.detected_h = 0;
        if (SDL_GetCurrentDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0) {
            ctx->config.cfg.screen_w = ctx->config.cfg.detected_w = dm.w;
            ctx->config.cfg.screen_h = ctx->config.cfg.detected_h = dm.h;
        } else {
            ctx->config.cfg.screen_w = 640;
            ctx->config.cfg.screen_h = 480;
        }
    }
    // Font sizes: every role auto (follows the screen, base 18 and 16 for the hex viewer)
    for (int r = 0; r < UI_FONT_ROLES; r++) ctx->config.cfg.font_override[r] = UI_FONT_AUTO;
    ctx->config.cfg.explicit_w = 0;
    ctx->config.cfg.explicit_h = 0;
    ctx->config.cfg.config_version = 0;

    strcpy(ctx->config.cfg.start_left,       "/");
    strcpy(ctx->config.cfg.start_right,      "/mnt/mmc");
    ctx->config.cfg.gamecontrollerdb[0] = '\0';  // empty = look for gamecontrollerdb.txt next to exe
    ctx->config.cfg.font_path[0] = '\0';  // blank → fonts_scan() picks first from ./fonts/
    ctx->config.cfg.show_system_fonts = false;
    ctx->config.cfg.extra_image_ext_count = 0;
    ctx->config.cfg.extra_text_ext_count  = 0;
    ctx->config.cfg.show_hidden   = false;
    ctx->config.cfg.remember_dirs = false;
    ctx->config.cfg.exec_scripts  = false;
    ctx->config.cfg.single_pane        = false;
    ctx->config.cfg.paste_to_opposite  = false;
    ctx->config.cfg.tint_icons    = true;
    ctx->config.cfg.ui_sounds     = true;
    ctx->config.cfg.rotation      = 0;
    ctx->config.cfg.screen_rotation = 0;   // the size read here is the physical one
    strncpy(ctx->config.cfg.language_name, "English", sizeof(ctx->config.cfg.language_name) - 1);
    ctx->config.cfg.language_name[sizeof(ctx->config.cfg.language_name) - 1] = '\0';

    // Default theme = built-in Dark fallback (overwritten below if file found)
    ctx->config.cfg.theme = dark_fallback;

    // Explorer / global keys
    ctx->config.cfg.k_confirm = SDL_CONTROLLER_BUTTON_A;
    ctx->config.cfg.k_back    = SDL_CONTROLLER_BUTTON_B;
    ctx->config.cfg.k_menu    = SDL_CONTROLLER_BUTTON_Y;
    ctx->config.cfg.k_mark    = SDL_CONTROLLER_BUTTON_BACK;
    ctx->config.cfg.k_pgup    = SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
    ctx->config.cfg.k_pgdn    = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
    ctx->config.cfg.k_menu2   = SDL_CONTROLLER_BUTTON_GUIDE;
    ctx->config.cfg.two_menu_mode = false;

    // OSK keys
    ctx->config.cfg.osk_k_type   = SDL_CONTROLLER_BUTTON_A;
    ctx->config.cfg.osk_k_bksp   = SDL_CONTROLLER_BUTTON_X;
    ctx->config.cfg.osk_k_shift  = SDL_CONTROLLER_BUTTON_Y;
    ctx->config.cfg.osk_k_cancel = SDL_CONTROLLER_BUTTON_B;
    ctx->config.cfg.osk_k_toggle = SDL_CONTROLLER_BUTTON_BACK;
    ctx->config.cfg.osk_k_ins    = SDL_CONTROLLER_BUTTON_START;

    // Keyboard mode defaults
    ctx->config.cfg.keyboard_mode  = false;
    ctx->config.cfg.kbd_k_confirm  = SDLK_RETURN;
    ctx->config.cfg.kbd_k_back     = SDLK_ESCAPE;
    ctx->config.cfg.kbd_k_menu     = SDLK_m;
    ctx->config.cfg.kbd_k_mark     = SDLK_TAB;
    ctx->config.cfg.kbd_k_pgup     = SDLK_PAGEUP;
    ctx->config.cfg.kbd_k_pgdn     = SDLK_PAGEDOWN;
    ctx->config.cfg.kbd_k_menu2    = SDLK_F1;
    ctx->config.cfg.kbd_k_x        = SDLK_BACKSPACE;
    ctx->config.cfg.kbd_k_start    = SDLK_INSERT;
    strncpy(ctx->config.cfg.kbd_label_confirm, "A",     sizeof(ctx->config.cfg.kbd_label_confirm) - 1);
    strncpy(ctx->config.cfg.kbd_label_back,    "B",     sizeof(ctx->config.cfg.kbd_label_back)    - 1);
    strncpy(ctx->config.cfg.kbd_label_menu,    "Y",     sizeof(ctx->config.cfg.kbd_label_menu)    - 1);
    strncpy(ctx->config.cfg.kbd_label_mark,    "Select",sizeof(ctx->config.cfg.kbd_label_mark)    - 1);
    strncpy(ctx->config.cfg.kbd_label_pgup,    "L1",    sizeof(ctx->config.cfg.kbd_label_pgup)    - 1);
    strncpy(ctx->config.cfg.kbd_label_pgdn,    "R1",    sizeof(ctx->config.cfg.kbd_label_pgdn)    - 1);
    strncpy(ctx->config.cfg.kbd_label_menu2,   "Guide", sizeof(ctx->config.cfg.kbd_label_menu2)   - 1);
    strncpy(ctx->config.cfg.kbd_label_x,       "X",     sizeof(ctx->config.cfg.kbd_label_x)       - 1);
    strncpy(ctx->config.cfg.kbd_label_start,   "Start", sizeof(ctx->config.cfg.kbd_label_start)   - 1);

    // ── Locate config file ────────────────────────────────────────────────────
    char config_path[MAX_PATH];
    get_config_path(ctx, config_path);

    // ── First pass: load themes from config.ini ───────────────────────────────
    ctx->config.named_theme_count   = 0;
    ctx->config.current_named_theme = -1;

    {
        FILE *tf = fopen(config_path, "r");
        load_themes_from_file(ctx, tf);
        if (tf) fclose(tf);
    }

    // ── Second: load per-file themes from sibling theme/ directory ──────────────
    {
        char theme_dir[MAX_PATH];
        get_sibling_path("theme", theme_dir);
        load_themes_from_dir(ctx, theme_dir);
    }

    // If no file-based themes were found, seed with the built-in Dark fallback
    if (ctx->config.named_theme_count == 0) {
        ctx->config.named_theme_count = 1;
        strncpy(ctx->config.named_themes[0].name, "Dark", MAX_THEME_NAME - 1);
        ctx->config.named_themes[0].colors = dark_fallback;
    }

    // ── Main config.ini parse (non-theme keys; [Theme] sections were read above)
    FILE *f = fopen(config_path, "r");
    if (!f) {
        // No config file — apply Dark (or first available theme) and return
        apply_default_theme(ctx);
        return;
    }

    char line[CONFIG_LINE_MAX];
    char cur_section[64] = "";
    bool in_inline_theme = false;  // true when we're in [Theme] / [Theme.X] section
    bool too_long;

    while (read_line(f, line, sizeof(line), &too_long)) {
        if (too_long) {
            vtree_log("[config] a line longer than %d characters was ignored\n", (int)sizeof(line) - 1);
            continue;
        }
        char *t = trim(line);
        if (t[0] == '\0' || t[0] == '#') continue;

        if (t[0] == '[') {
            char *close = strchr(t, ']');
            if (close) { *close = '\0'; strncpy(cur_section, t + 1, 63); cur_section[63] = '\0'; }
            // If we hit a [Theme…] section, mark that we should not re-parse it here
            // (already loaded by load_themes_from_file above).
            in_inline_theme = (strncmp(cur_section, "Theme", 5) == 0);
            continue;
        }

        // Skip theme color lines — handled already
        if (in_inline_theme) continue;

        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim(t);
        char *v = trim(eq + 1);

        // [Display]
        // Sizes and the version are digits only; anything else is ignored (a size is then
        // detected; a malformed version is taken as the current one, so that the legacy
        // font migration never runs on a file that was only damaged)
        if      (strcmp(k, "ScreenWidth")      == 0) { int v2; if (ui_parse_uint(v, UI_DIM_MAX, &v2) && v2 > 0) { ctx->config.cfg.screen_w = ctx->config.cfg.explicit_w = v2; } }
        else if (strcmp(k, "ScreenHeight")     == 0) { int v2; if (ui_parse_uint(v, UI_DIM_MAX, &v2) && v2 > 0) { ctx->config.cfg.screen_h = ctx->config.cfg.explicit_h = v2; } }
        else if (strcmp(k, "ConfigVersion")    == 0) {
            int v2;
            if (ui_parse_uint(v, 1000000, &v2)) ctx->config.cfg.config_version = v2;
            else { vtree_log("[config] ConfigVersion=%s is not a number; taken as %d\n", v, CONFIG_VERSION); ctx->config.cfg.config_version = CONFIG_VERSION; }
        }
        else if (strcmp(k, "FontSizeList")     == 0) parse_font_size(k, v, &ctx->config.cfg.font_override[UI_FONT_LIST]);
        else if (strcmp(k, "FontSizeHeader")   == 0) parse_font_size(k, v, &ctx->config.cfg.font_override[UI_FONT_HEADER]);
        else if (strcmp(k, "FontSizeFooter")   == 0) parse_font_size(k, v, &ctx->config.cfg.font_override[UI_FONT_FOOTER]);
        else if (strcmp(k, "FontSizeMenu")     == 0) parse_font_size(k, v, &ctx->config.cfg.font_override[UI_FONT_MENU]);
        else if (strcmp(k, "FontSizeHex")      == 0) parse_font_size(k, v, &ctx->config.cfg.font_override[UI_FONT_HEX]);
        else if (strcmp(k, "FontFile")         == 0) copy_str(ctx->config.cfg.font_path, v, sizeof(ctx->config.cfg.font_path));
        else if (strcmp(k, "ShowSystemFonts") == 0) ctx->config.cfg.show_system_fonts = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        // [General]
        else if (strcmp(k, "ShowHidden")   == 0) ctx->config.cfg.show_hidden   = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "RememberDirs") == 0) ctx->config.cfg.remember_dirs = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "ExecScripts")  == 0) ctx->config.cfg.exec_scripts  = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "SinglePane")      == 0) ctx->config.cfg.single_pane      = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "PasteToOpposite") == 0) ctx->config.cfg.paste_to_opposite = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "TwoMenuMode")  == 0) ctx->config.cfg.two_menu_mode = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "TintIcons")    == 0) ctx->config.cfg.tint_icons    = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "UISounds")     == 0) ctx->config.cfg.ui_sounds     = (strcmp(v,"true")==0 || strcmp(v,"1")==0);
        else if (strcmp(k, "Rotation")     == 0) { int r; ctx->config.cfg.rotation = (ui_parse_uint(v, 3, &r)) ? r : 0; }
        else if (strcmp(k, "Language")     == 0) copy_str(ctx->config.cfg.language_name, v, sizeof(ctx->config.cfg.language_name));
        // [Paths]
        // realpath() may write up to PATH_MAX (4096) bytes, which would overflow
        // start_left/right (MAX_PATH = 1024). Resolve into a malloc'd buffer
        // (realpath(...,NULL), POSIX.1-2008) and bounded-copy; fall back to the
        // raw value if the path can't be resolved.
        else if (strcmp(k, "StartDirectoryLeft")  == 0) { char *rp = realpath(v, NULL); copy_str(ctx->config.cfg.start_left,  rp ? rp : v, sizeof(ctx->config.cfg.start_left));  free(rp); }
        else if (strcmp(k, "StartDirectoryRight") == 0) { char *rp = realpath(v, NULL); copy_str(ctx->config.cfg.start_right, rp ? rp : v, sizeof(ctx->config.cfg.start_right)); free(rp); }
        else if (strcmp(k, "GameControllerDB")    == 0) copy_str(ctx->config.cfg.gamecontrollerdb, v, sizeof(ctx->config.cfg.gamecontrollerdb));
        // [Keys]
        else if (strcmp(k, "KeyConfirm") == 0) ctx->config.cfg.k_confirm = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyBack")    == 0) ctx->config.cfg.k_back    = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyMenu")    == 0) ctx->config.cfg.k_menu    = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyMenu2")   == 0) ctx->config.cfg.k_menu2   = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyMark")    == 0) ctx->config.cfg.k_mark    = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyPgUp")    == 0) ctx->config.cfg.k_pgup    = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "KeyPgDn")    == 0) ctx->config.cfg.k_pgdn    = SDL_GameControllerGetButtonFromString(v);
        // [OskKeys]
        else if (strcmp(k, "OskKeyType")   == 0) ctx->config.cfg.osk_k_type   = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "OskKeyBksp")   == 0) ctx->config.cfg.osk_k_bksp   = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "OskKeyShift")  == 0) ctx->config.cfg.osk_k_shift  = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "OskKeyCancel") == 0) ctx->config.cfg.osk_k_cancel = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "OskKeyToggle") == 0) ctx->config.cfg.osk_k_toggle = SDL_GameControllerGetButtonFromString(v);
        else if (strcmp(k, "OskKeyIns")    == 0) ctx->config.cfg.osk_k_ins    = SDL_GameControllerGetButtonFromString(v);
        // [KbdKeys] — keyboard mode bindings
        else if (strcmp(k, "KbdConfirm")  == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_confirm = kc; }
        else if (strcmp(k, "KbdBack")     == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_back    = kc; }
        else if (strcmp(k, "KbdMenu")     == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_menu    = kc; }
        else if (strcmp(k, "KbdMark")     == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_mark    = kc; }
        else if (strcmp(k, "KbdPgUp")     == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_pgup    = kc; }
        else if (strcmp(k, "KbdPgDn")     == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_pgdn    = kc; }
        else if (strcmp(k, "KbdMenu2")    == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_menu2   = kc; }
        else if (strcmp(k, "KbdX")        == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_x       = kc; }
        else if (strcmp(k, "KbdStart")    == 0) { SDL_Keycode kc = SDL_GetKeyFromName(v); if (kc != SDLK_UNKNOWN) ctx->config.cfg.kbd_k_start   = kc; }
        else if (strcmp(k, "KbdLabelConfirm") == 0) copy_str(ctx->config.cfg.kbd_label_confirm, v, sizeof(ctx->config.cfg.kbd_label_confirm));
        else if (strcmp(k, "KbdLabelBack")    == 0) copy_str(ctx->config.cfg.kbd_label_back,    v, sizeof(ctx->config.cfg.kbd_label_back));
        else if (strcmp(k, "KbdLabelMenu")    == 0) copy_str(ctx->config.cfg.kbd_label_menu,    v, sizeof(ctx->config.cfg.kbd_label_menu));
        else if (strcmp(k, "KbdLabelMark")    == 0) copy_str(ctx->config.cfg.kbd_label_mark,    v, sizeof(ctx->config.cfg.kbd_label_mark));
        else if (strcmp(k, "KbdLabelPgUp")    == 0) copy_str(ctx->config.cfg.kbd_label_pgup,    v, sizeof(ctx->config.cfg.kbd_label_pgup));
        else if (strcmp(k, "KbdLabelPgDn")    == 0) copy_str(ctx->config.cfg.kbd_label_pgdn,    v, sizeof(ctx->config.cfg.kbd_label_pgdn));
        else if (strcmp(k, "KbdLabelMenu2")   == 0) copy_str(ctx->config.cfg.kbd_label_menu2,   v, sizeof(ctx->config.cfg.kbd_label_menu2));
        else if (strcmp(k, "KbdLabelX")       == 0) copy_str(ctx->config.cfg.kbd_label_x,       v, sizeof(ctx->config.cfg.kbd_label_x));
        else if (strcmp(k, "KbdLabelStart")   == 0) copy_str(ctx->config.cfg.kbd_label_start,   v, sizeof(ctx->config.cfg.kbd_label_start));
        // [ActiveTheme] — name of the theme to activate on startup
        else if (strcmp(k, "ActiveTheme") == 0) {
            for (int i = 0; i < ctx->config.named_theme_count; i++) {
                if (strcmp(ctx->config.named_themes[i].name, v) == 0) {
                    apply_theme_preset(ctx, i);
                    break;
                }
            }
        }
        // [FileTypes] — extra extensions appended to built-in lists
        // Values are space and/or comma separated; leading dot is optional.
        else if (strcmp(k, "ExtraImageExts") == 0 || strcmp(k, "ExtraTextExts") == 0) {
            bool is_img = (strcmp(k, "ExtraImageExts") == 0);
            int  *cnt   = is_img ? &ctx->config.cfg.extra_image_ext_count : &ctx->config.cfg.extra_text_ext_count;
            // Tokenise on spaces and commas
            char copy[512]; strncpy(copy, v, 511); copy[511] = '\0';
            char *tok = strtok(copy, " ,\t");
            while (tok && *cnt < MAX_EXTRA_EXTS) {
                char ext[MAX_EXT_LEN];
                int ei = 0;
                // Ensure leading dot
                if (tok[0] != '.') ext[ei++] = '.';
                while (*tok && ei < MAX_EXT_LEN - 1)
                    ext[ei++] = (char)tolower((unsigned char)*tok++);
                ext[ei] = '\0';
                if (is_img)
                    copy_str(ctx->config.cfg.extra_image_exts[*cnt], ext, sizeof(ctx->config.cfg.extra_image_exts[*cnt]));
                else
                    copy_str(ctx->config.cfg.extra_text_exts[*cnt],  ext, sizeof(ctx->config.cfg.extra_text_exts[*cnt]));
                (*cnt)++;
                tok = strtok(NULL, " ,\t");
            }
        }
    }
    fclose(f);

    // A file without ConfigVersion=2 is a legacy one: a font size equal to a size that
    // was shipped as a default becomes auto (so the screen scale applies), anything
    // else stays the user's explicit choice.  Logged once per key; the next Save
    // Config writes version 2.
    if (ctx->config.cfg.config_version < 2) {
        // The same for a screen size that the old build wrote as the detected one
        // (it saved the size it ran at): that is auto, not a pinned size
        if (ctx->config.cfg.detected_w > 0 && ctx->config.cfg.explicit_w == ctx->config.cfg.detected_w) {
            vtree_log("[config] ScreenWidth=%d (legacy file, the detected size) -> auto\n", ctx->config.cfg.explicit_w);
            ctx->config.cfg.explicit_w = 0;
        }
        if (ctx->config.cfg.detected_h > 0 && ctx->config.cfg.explicit_h == ctx->config.cfg.detected_h) {
            vtree_log("[config] ScreenHeight=%d (legacy file, the detected size) -> auto\n", ctx->config.cfg.explicit_h);
            ctx->config.cfg.explicit_h = 0;
        }
        static const char *const font_keys[UI_FONT_ROLES] = {
            "FontSizeList", "FontSizeHeader", "FontSizeFooter", "FontSizeMenu", "FontSizeHex"
        };
        for (int r = 0; r < UI_FONT_ROLES; r++) {
            int old = ctx->config.cfg.font_override[r];
            int now = ui_font_legacy_migrate((UiFontRole)r, old);
            if (old != now) {
                vtree_log("[config] %s=%d (legacy file) -> auto\n", font_keys[r], old);
                ctx->config.cfg.font_override[r] = now;
            }
        }
    }

    // If no [ActiveTheme] line matched, apply Dark (or first available theme)
    if (ctx->config.current_named_theme < 0)
        apply_default_theme(ctx);
}

// ---------------------------------------------------------------------------
bool save_config(AppContext *ctx) {
    char config_path[MAX_PATH];
    char tmp_path[MAX_PATH];
    if (ctx->config.configfile[0]) {
        // A file named with -c is always the one saved to (created if it is missing),
        // whether or not it existed when the configuration was loaded
        copy_str(config_path, ctx->config.configfile, sizeof(config_path));
        vtree_log("Saving configuration file: %s\n", config_path);
    } else {
        get_config_path(ctx, config_path);
    }
    // Atomic save: write to .tmp, then rename over the live config so a crash
    // mid-write can never leave a truncated config.ini behind.
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", config_path);
    if (tn < 0 || (size_t)tn >= sizeof(tmp_path)) {
        vtree_log("[config] save FAILED (path too long): %s\n", config_path);
        return false;
    }
    // A stale temporary file (or a symlink put at its name) is removed, and the new
    // one is created exclusively without following symlinks
    unlink(tmp_path);
    // The new file keeps the mode of the one it replaces (0644 if there is none)
    struct stat old_st;
    // (permission bits only: setuid, setgid and sticky are dropped, and a configuration
    // file is never executable)
    mode_t mode = (stat(config_path, &old_st) == 0 && S_ISREG(old_st.st_mode)) ? (old_st.st_mode & 0666) : 0644;
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
    int open_err = errno;
    if (fd >= 0) (void)fchmod(fd, mode);              // (the umask may have cut the mode in open)
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0) {                                   // the file exists but has no stream: remove it
            open_err = errno ? errno : ENOMEM;
            close(fd);
            unlink(tmp_path);
        }
        vtree_log("[config] save FAILED (open): %s (errno %d: %s)\n", tmp_path, open_err, strerror(open_err));
        return false;
    }

    fprintf(f, "[General]\n");
    fprintf(f, "ConfigVersion=%d\n", CONFIG_VERSION);          // font sizes are auto or pixels from version 2
    fprintf(f, "ShowHidden=%s\n",   ctx->config.cfg.show_hidden   ? "true" : "false");
    fprintf(f, "RememberDirs=%s\n", ctx->config.cfg.remember_dirs ? "true" : "false");
    fprintf(f, "ExecScripts=%s\n",  ctx->config.cfg.exec_scripts  ? "true" : "false");
    fprintf(f, "SinglePane=%s\n",        ctx->config.cfg.single_pane        ? "true" : "false");
    fprintf(f, "PasteToOpposite=%s\n",   ctx->config.cfg.paste_to_opposite  ? "true" : "false");
    fprintf(f, "TwoMenuMode=%s\n", ctx->config.cfg.two_menu_mode ? "true" : "false");
    fprintf(f, "TintIcons=%s\n",    ctx->config.cfg.tint_icons    ? "true" : "false");
    fprintf(f, "UISounds=%s\n",     ctx->config.cfg.ui_sounds     ? "true" : "false");
    put_value(f, "Language", ctx->config.cfg.language_name, "");

    fprintf(f, "\n[Display]\n");
    // The physical size the user set (in config.ini or Settings), or 0 = detect.  It is
    // written from its own fields, never from screen_w/h, which hold the size detected
    // or the logical size in use (swapped by a 90/270 degree rotation), so a config
    // copied to another device is not pinned to this one's size.
    fprintf(f, "ScreenWidth=%d\n",   ctx->config.cfg.explicit_w > 0 ? ctx->config.cfg.explicit_w : 0);
    fprintf(f, "ScreenHeight=%d\n",  ctx->config.cfg.explicit_h > 0 ? ctx->config.cfg.explicit_h : 0);
    fprintf(f, "Rotation=%d\n",      ctx->config.cfg.rotation);
    fprintf(f, "# auto = scale with the screen; a number = fixed size in pixels (8..128)\n");
    static const char *const font_keys[UI_FONT_ROLES] = {
        "FontSizeList", "FontSizeHeader", "FontSizeFooter", "FontSizeMenu", "FontSizeHex"
    };
    for (int r = 0; r < UI_FONT_ROLES; r++) {
        int ov = ctx->config.cfg.font_override[r];
        if (ov > 0) fprintf(f, "%s=%d\n", font_keys[r], ov);     // the stored override, not the clamped size
        else        fprintf(f, "%s=auto\n", font_keys[r]);
    }
    put_value(f, "FontFile", ctx->config.cfg.font_path, "");
    fprintf(f, "ShowSystemFonts=%s\n", ctx->config.cfg.show_system_fonts ? "true" : "false");

    fprintf(f, "\n[Paths]\n");
    put_value(f, "StartDirectoryLeft",  ctx->config.cfg.start_left,  "/");
    put_value(f, "StartDirectoryRight", ctx->config.cfg.start_right, "/");
    fprintf(f, "# Path to gamecontrollerdb.txt; leave blank to search next to the executable.\n");
    put_value(f, "GameControllerDB", ctx->config.cfg.gamecontrollerdb, "");

    fprintf(f, "\n[Keys]\n");
    fprintf(f, "# SDL GameController button names: a, b, x, y, back, start, leftshoulder, rightshoulder, guide\n");
    const char *s;
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_confirm); fprintf(f, "KeyConfirm=%s\n", s ? s : "a");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_back);    fprintf(f, "KeyBack=%s\n",    s ? s : "b");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_menu);    fprintf(f, "KeyMenu=%s\n",    s ? s : "guide");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_menu2);   fprintf(f, "KeyMenu2=%s\n",   s ? s : "guide");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_mark);    fprintf(f, "KeyMark=%s\n",    s ? s : "y");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_pgup);    fprintf(f, "KeyPgUp=%s\n",    s ? s : "leftshoulder");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.k_pgdn);    fprintf(f, "KeyPgDn=%s\n",    s ? s : "rightshoulder");

    fprintf(f, "\n[OskKeys]\n");
    fprintf(f, "# On-screen keyboard keys — independent from explorer keys, fully rebindable.\n");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_type);   fprintf(f, "OskKeyType=%s\n",   s ? s : "a");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_bksp);   fprintf(f, "OskKeyBksp=%s\n",   s ? s : "x");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_shift);  fprintf(f, "OskKeyShift=%s\n",  s ? s : "y");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_cancel); fprintf(f, "OskKeyCancel=%s\n", s ? s : "b");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_toggle); fprintf(f, "OskKeyToggle=%s\n", s ? s : "back");
    s = SDL_GameControllerGetStringForButton(ctx->config.cfg.osk_k_ins);    fprintf(f, "OskKeyIns=%s\n",    s ? s : "leftshoulder");

    fprintf(f, "\n[KbdKeys]\n");
    fprintf(f, "# Keyboard mode bindings (used when --keyb is active).\n");
    fprintf(f, "# Key names: Return, Escape, Space, Tab, Backspace, Insert, Delete,\n");
    fprintf(f, "#   PageUp, PageDown, F1-F12, Up, Down, Left, Right, or single letters.\n");
    // (key names come from SDL, but go through the same one-line guard as every value;
    // the fallback is the default key's name)
    put_value(f, "KbdConfirm", SDL_GetKeyName(ctx->config.cfg.kbd_k_confirm), "Return");
    put_value(f, "KbdBack",    SDL_GetKeyName(ctx->config.cfg.kbd_k_back),    "Escape");
    put_value(f, "KbdMenu",    SDL_GetKeyName(ctx->config.cfg.kbd_k_menu),    "M");
    put_value(f, "KbdMark",    SDL_GetKeyName(ctx->config.cfg.kbd_k_mark),    "Tab");
    put_value(f, "KbdPgUp",    SDL_GetKeyName(ctx->config.cfg.kbd_k_pgup),    "PageUp");
    put_value(f, "KbdPgDn",    SDL_GetKeyName(ctx->config.cfg.kbd_k_pgdn),    "PageDown");
    put_value(f, "KbdMenu2",   SDL_GetKeyName(ctx->config.cfg.kbd_k_menu2),   "F1");
    put_value(f, "KbdX",       SDL_GetKeyName(ctx->config.cfg.kbd_k_x),       "Backspace");
    put_value(f, "KbdStart",   SDL_GetKeyName(ctx->config.cfg.kbd_k_start),   "Insert");
    fprintf(f, "# Physical button labels shown in hints when --keyb is active.\n");
    put_value(f, "KbdLabelConfirm", ctx->config.cfg.kbd_label_confirm, "");
    put_value(f, "KbdLabelBack",    ctx->config.cfg.kbd_label_back,    "");
    put_value(f, "KbdLabelMenu",    ctx->config.cfg.kbd_label_menu,    "");
    put_value(f, "KbdLabelMark",    ctx->config.cfg.kbd_label_mark,    "");
    put_value(f, "KbdLabelPgUp",    ctx->config.cfg.kbd_label_pgup,    "");
    put_value(f, "KbdLabelPgDn",    ctx->config.cfg.kbd_label_pgdn,    "");
    put_value(f, "KbdLabelMenu2",   ctx->config.cfg.kbd_label_menu2,   "");
    put_value(f, "KbdLabelX",       ctx->config.cfg.kbd_label_x,       "");
    put_value(f, "KbdLabelStart",   ctx->config.cfg.kbd_label_start,   "");

    // Write active theme name so it's restored on next launch
    fprintf(f, "\n[ActiveTheme]\n");
    if (ctx->config.current_named_theme >= 0 && ctx->config.current_named_theme < ctx->config.named_theme_count)
        put_value(f, "ActiveTheme", ctx->config.named_themes[ctx->config.current_named_theme].name, "Dark");
    else
        fprintf(f, "# ActiveTheme=Dark\n");

    // Write extra extension lists (only if non-empty, to keep the file clean)
    fprintf(f, "\n[FileTypes]\n");
    fprintf(f, "# Extra extensions appended to the built-in image/text lists.\n");
    fprintf(f, "# Space or comma separated, leading dot optional. Example: .raw .exr\n");
    fprintf(f, "ExtraImageExts=");
    for (int i = 0; i < ctx->config.cfg.extra_image_ext_count; i++)
        fprintf(f, "%s%s", i ? " " : "", ctx->config.cfg.extra_image_exts[i]);
    fprintf(f, "\n");
    fprintf(f, "ExtraTextExts=");
    for (int i = 0; i < ctx->config.cfg.extra_text_ext_count; i++)
        fprintf(f, "%s%s", i ? " " : "", ctx->config.cfg.extra_text_exts[i]);
    fprintf(f, "\n");

    // Flush to the file and to the disk before the rename, so a power cut cannot leave
    // the new name pointing at an empty or partial file.  errno is saved right after
    // the call that failed, before anything else can change it.
    int err = 0;
    bool ok = true;
    errno = 0;
    if (fflush(f) != 0 || ferror(f)) { ok = false; err = errno; }
    if (ok && fsync(fileno(f)) != 0) { ok = false; err = errno; }
    if (fclose(f) != 0 && ok) { ok = false; err = errno; }
    if (!ok) {
        if (err == 0) err = EIO;       // ferror() says only that a write failed, not why
        vtree_log("[config] save FAILED (write): %s (errno %d: %s)\n", tmp_path, err, strerror(err));
        unlink(tmp_path);
        return false;
    }
    if (rename(tmp_path, config_path) != 0) {
        err = errno;
        vtree_log("[config] save FAILED (rename): %s (errno %d: %s)\n", config_path, err, strerror(err));
        unlink(tmp_path);
        return false;
    }
    // Make the rename itself durable: sync the directory (best effort, not an error)
    char dir[MAX_PATH];
    copy_str(dir, config_path, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash) { if (slash == dir) dir[1] = '\0'; else *slash = '\0'; }
    else copy_str(dir, ".", sizeof(dir));
    int dfd = open(dir, O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    return true;
}
