#ifndef VTREE_TYPES_H
#define VTREE_TYPES_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include "ui_scale.h"

#define MAX_PATH           1024
#define MAX_FILES          1000   // no longer used (was the imgview sibling cap)
#define FILES_INIT_CAP     512

typedef enum {
    MODE_EXPLORER,
    MODE_CONTEXT_MENU,
    MODE_SETTINGS,
    MODE_OSK,
    MODE_VIEW_CHOOSE,   // "Open as: Text / Hex / Cancel" picker
    MODE_VIEW_TEXT,     // text viewer / editor
    MODE_VIEW_HEX,      // hex viewer / editor
    MODE_VIEW_IMAGE,    // image viewer
    MODE_SNAKE,         // easter egg
} AppMode;
typedef enum { OP_NONE, OP_COPY, OP_CUT } FileOp;
typedef enum { OSK_LOWER, OSK_UPPER, OSK_SPECIAL, OSK_LAYER_COUNT } OSKLayer;
typedef enum { OSK_FOR_RENAME, OSK_FOR_TEXT_EDIT, OSK_FOR_NEW_FILE, OSK_FOR_NEW_DIR, OSK_FOR_SETTINGS_PATH, OSK_FOR_TV_SEARCH } OSKPurpose;

typedef struct {
    char     buf[256];      // text buffer
    int      len;           // strlen(buf)
    int      cursor;        // insertion point (0..len), caret position
    bool     insert_mode;   // true = insert (default), false = overwrite
    bool     kb_visible;    // keyboard grid visible (can be toggled)
    int      scroll_x;      // horizontal pixel scroll offset for input field
    int      row, col;      // grid focus: row 0..OSK_CHAR_ROWS-1 or OSK_CHAR_ROWS (action)
    char     orig_name[256];
    char     dir_path[MAX_PATH];
    OSKLayer layer;
} OSKState;

typedef struct { char name[256]; bool is_dir; bool is_link; bool marked; long long size; } FileEntry;
/* keep_start_dir: the pane shows "/" only because its configured start folder
 * could not be opened, so Remember Directories must not save over that setting.
 * load_dir clears it when the pane moves to a different path. */
typedef struct { char current_path[MAX_PATH]; FileEntry *files; int file_capacity, file_count, selected_index, scroll_offset; bool keep_start_dir; } AppState;

typedef struct {
    SDL_Color bg, alt_bg, header_bg, text, text_disabled, link, highlight_bg, highlight_text, marked;
    SDL_Color menu_bg;
    SDL_Color menu_border;
    // Hex-viewer byte-category colours (optional per theme; fallback = built-in Dark values)
    SDL_Color hex_zero;    // 0x00          — null bytes
    SDL_Color hex_ctrl;    // 0x01–0x1F     — control codes
    SDL_Color hex_space;   // 0x20          — space character
    SDL_Color hex_punct;   // punctuation / symbols
    SDL_Color hex_digit;   // 0x30–0x39     — ASCII digits
    SDL_Color hex_letter;  // A–Z, a–z      — ASCII letters
    SDL_Color hex_high;    // 0x80–0xFE     — high/non-ASCII bytes
    SDL_Color hex_full;    // 0xFF          — all-ones byte
    // The accent (pane titles, selection bars, switches, modal edges and stripes): optional.
    // alpha 0 = not set by the theme, the accent is then LinkText (see theme_accent()).  The
    // loader sets alpha 255 when it reads a valid Accent=.  All members are SDL_Color, so the
    // struct has no padding and can be compared with memcmp (the palette cache does).
    SDL_Color accent;
} Theme;

// The accent colour of a theme: its Accent key if it has one, else LinkText.
static inline SDL_Color theme_accent(const Theme *t) { return t->accent.a ? t->accent : t->link; }

// ---------------------------------------------------------------------------
// Named theme loaded from file (config.ini [Theme.Name] or theme.ini)
// ---------------------------------------------------------------------------
#define MAX_NAMED_THEMES 32
#define MAX_THEME_NAME   64

typedef struct {
    char  name[MAX_THEME_NAME];
    Theme colors;
} NamedTheme;

typedef struct {
    int screen_w, screen_h;
    // Font sizes: the stored override in pixels per role (UiFontRole), 0 = auto (the
    // size follows the screen).  The size actually in use is render.ui.font_px[].
    int font_override[UI_FONT_ROLES];
    // The physical ScreenWidth/ScreenHeight set explicitly (in config.ini or Settings)
    // rather than detected; Save Config writes 0 for the others
    // (kept apart from screen_w/h, which main.c overwrites with the logical size in
    // use: the user's own value is what Save Config writes, never that derived size)
    int  explicit_w, explicit_h;   // physical ScreenWidth/Height set in config.ini or Settings; 0 = detect
    // The physical display size as detected at start (0 = not known); an explicit size
    // that is set back to it is no longer explicit
    int  detected_w, detected_h;
    int  config_version;  // ConfigVersion read from config.ini; 0 = none (a legacy file)
    char start_left[MAX_PATH], start_right[MAX_PATH];
    char gamecontrollerdb[MAX_PATH];   // path to gamecontrollerdb.txt; "" = next to the binary, then /usr/lib
    Theme theme;
    // Explorer / global keys
    SDL_GameControllerButton k_confirm, k_back, k_menu, k_mark;
    SDL_GameControllerButton k_pgup, k_pgdn;   // page up / page down in file manager + viewers
    SDL_GameControllerButton k_menu2;          // system menu key (Settings/About/Exit) in two-menu mode
    // OSK-specific keys (independent, fully rebindable)
    SDL_GameControllerButton osk_k_type;    // press selected key       (default: a)
    SDL_GameControllerButton osk_k_bksp;   // backspace at cursor      (default: x)
    SDL_GameControllerButton osk_k_shift;  // cycle layer              (default: y)
    SDL_GameControllerButton osk_k_cancel; // cancel OSK               (default: b)
    SDL_GameControllerButton osk_k_toggle; // show / hide keyboard     (default: back)
    SDL_GameControllerButton osk_k_ins;    // toggle insert/overwrite  (default: start)
    // Extra file-type extensions (appended to built-in lists at runtime)
#define MAX_EXTRA_EXTS 64
#define MAX_EXT_LEN    16
    char font_path[MAX_PATH];              // FontFile=: a file in fonts/ ("font.ttf") or "system/<path>"
    bool show_system_fonts;                // also list the fonts under the system font folder
    char extra_image_exts[MAX_EXTRA_EXTS][MAX_EXT_LEN];
    int  extra_image_ext_count;
    char extra_text_exts[MAX_EXTRA_EXTS][MAX_EXT_LEN];
    int  extra_text_ext_count;
    bool show_hidden;    // show dotfiles / hidden entries
    bool remember_dirs;  // save pane paths on exit and restore on next launch
    bool exec_scripts;   // allow executing .sh files (experimental)
    bool single_pane;    // show only one full-width pane instead of the split view
    bool paste_to_opposite; // skip dest dialog and always paste into the non-active pane
    bool two_menu_mode;  // k_menu goes to file-ops directly; k_menu2 opens system menu
    bool tint_icons;     // tint file-list icons to match their row's theme colour
    bool ui_sounds;      // play subtle programmatic UI sounds
    int  rotation;       // display rotation: 0=none, 1=90°CW, 2=180°, 3=270°CW
    // The rotation screen_w/screen_h are laid out for.  Differs from rotation
    // between a change in Settings and app_apply_rotation().
    int  screen_rotation;
    char language_name[64];  // display name of the active language (e.g. "English")
    // Keyboard input mode (--keyb flag): use SDL_KEYDOWN instead of gamepad events
    bool keyboard_mode;
    SDL_Keycode kbd_k_confirm, kbd_k_back, kbd_k_menu, kbd_k_mark;
    SDL_Keycode kbd_k_pgup, kbd_k_pgdn, kbd_k_menu2;
    SDL_Keycode kbd_k_x;      // maps to SDL_CONTROLLER_BUTTON_X (osk_bksp / imgview zoom-out)
    SDL_Keycode kbd_k_start;  // maps to SDL_CONTROLLER_BUTTON_START (osk_ins)
    char kbd_label_confirm[32], kbd_label_back[32], kbd_label_menu[32], kbd_label_mark[32];
    char kbd_label_pgup[32],    kbd_label_pgdn[32],  kbd_label_menu2[32];
    char kbd_label_x[32],       kbd_label_start[32];
} AppConfig;

/* One clipboard entry.  src_path and name share one allocation, at src_path. */
typedef struct {
    char       *src_path;
    const char *name;       /* the name it is pasted under */
} ClipItem;

/* The clipboard has no size limit.  Its storage belongs to fileactions.c: only
 * the fileactions_clipboard_*() functions change the arrays, count or capacity;
 * others read them, and may set op. */
typedef struct {
    ClipItem    *items;     /* in the order they were taken */
    const char **by_path;   /* every src_path again, in strcmp() order */
    int          count, capacity;
    FileOp       op;
} Clipboard;

/* Progress of the running paste, shared between the paste thread (paste.c,
 * fileop.c) and the main thread.  volatile does not synchronise the threads;
 * replacing it with SDL_atomic is still outstanding. */
typedef struct {
    volatile bool      abort_requested;      /* set by the main thread, ends the copy loops */
    volatile long long bytes_done;           /* current file */
    volatile long long bytes_total;
    volatile int       files_done;           /* individual files completed (not clipboard items) */
    volatile int       files_total;          /* counted before copying starts */
    char               name[MAX_PATH];       /* current file, for display */
    char               copy_root[MAX_PATH];  /* source root for relative display paths */
} PasteProgress;

#endif /* VTREE_TYPES_H */
