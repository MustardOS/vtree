#ifndef APPCONTEXT_H
#define APPCONTEXT_H

#include <stdio.h>
#include <SDL2/SDL_ttf.h>
#include "vtree_types.h"
#include "flat_palette.h"
#include "text_fit.h"
#include "hint_line.h"

/* ---------------------------------------------------------------------------
 * AppConfigState — configuration and theme state.
 *
 * Owns: the parsed AppConfig, the loaded named-theme table and the config file
 * path given with --config.
 * ---------------------------------------------------------------------------
 */
typedef struct {
    AppConfig   cfg;                                 /* value-owned; load_config()/save_config() */
    NamedTheme  named_themes[MAX_NAMED_THEMES];
    int         named_theme_count;
    int         current_named_theme;                 /* index into named_themes[]; -1 = custom */
    char        configfile[MAX_PATH];
} AppConfigState;

/* ---------------------------------------------------------------------------
 * AppExplorerState — dual-pane explorer state.
 *
 * Owns: the two pane states (panes[i].files heap-allocated by load_dir),
 * the active-pane index, and the application mode.
 * It starts zeroed: active_pane=0, current_mode=MODE_EXPLORER=0 and no file
 * lists until the first load_dir() call.
 * ---------------------------------------------------------------------------
 */
typedef struct {
    AppState panes[2];      /* panes[i].files heap, owned here (load_dir)   */
    int      active_pane;   /* index of focused pane (0 or 1)               */
    AppMode  current_mode;  /* single source of truth for application state */
} AppExplorerState;

/* Indices into AppRender.font_osk.  The action labels (TAB, SPACE, ENTER) use
 * the field font. */
enum { OSK_FONT_KEY, OSK_FONT_KEY_SEL, OSK_FONT_FIELD, OSK_FONT_TITLE, OSK_FONT_COUNT };

/* Indices into AppRender.font_small, the app-wide small fonts: 72% of Font: List (keybind
 * badges, small row text), of Font: Header (group headings), of Font: Menu (L1/R1
 * badges) and of Font: Footer (the hint line's key badges).  The main handles (font_list, font_header, font_menu) draw the rest.  Roles of
 * equal pixel size share one handle.  ui_frame_prepare() keeps them open. */
enum {
    FONT_SMALL_ROW,
    FONT_SMALL_HEAD,
    FONT_SMALL_MENU,
    FONT_SMALL_FOOT,        /* 72% of Font: Footer: the labels of the hint line's key badges */
    FONT_SMALL_COUNT
};

/* ---------------------------------------------------------------------------
 * AppRender — SDL window/renderer and fonts.
 *
 * main.c creates the window, renderer and controller and destroys them on the
 * way out; fonts.c opens and closes the fonts.
 *
 * font_osk:  the keyboard's own handles (indices below), owned and opened by
 *            fonts.c on demand (fonts_osk_ensure); NULL until then.
 * font_small: the small handles, likewise (fonts_small_ensure).
 * flat_cache, fit_cache: the Flat palette for the current theme and the shared text-fit
 *            cache (ui_flat_palette, ui_fit_text).  Plain values; main thread only.
 * font_path: full resolved path of the currently active font file (also used
 *            by the hex viewer's auto-sizer).
 * exe_dir:   directory containing the vtree binary.
 *
 * The rotation render target and the physical display size are private to
 * main.c.
 * ---------------------------------------------------------------------------
 */
typedef struct {
    SDL_Window        *window;
    SDL_Renderer      *renderer;
    SDL_GameController *pad;
    TTF_Font *font_list, *font_header, *font_footer, *font_menu, *font_hex;
    TTF_Font *font_osk[OSK_FONT_COUNT];   /* on-screen keyboard fonts, sized from the key size */
    TTF_Font *font_small[FONT_SMALL_COUNT];   /* small fonts (72% of List, Header, Menu) */
    FlatPaletteCache flat_cache;
    TextFitCache     fit_cache;
    HintLineCache    hint_cache;      /* laid-out key-hint lines (ui_draw_footer_hints) */
    unsigned        fit_epoch, fit_main_gen, fit_small_gen, fit_osk_gen;   /* what fit_cache was last used at */
    /* The logical size actually rendered (set at startup and by app_apply_rotation;
     * never the Screen Width/Height rows being edited), and the screen scale and font
     * sizes derived from it (written only by fonts_open/fonts_reload). */
    int        view_w, view_h;
    UiScale    ui;
    char       font_path[MAX_PATH];           /* resolved active font */
    char       exe_dir[MAX_PATH];             /* directory of the binary */
} AppRender;

/* ---------------------------------------------------------------------------
 * AppInput — on-screen keyboard state.
 *
 * osk_path_target is a borrowed (non-owning) pointer into settings/cfg
 * storage; it is set by osk_enter_path() and cleared in osk_confirm() or
 * on cancel.  Its lifetime must not outlast the pointed-to storage.
 * ---------------------------------------------------------------------------
 */
typedef struct {
    OSKState   osk;
    OSKPurpose osk_purpose;
    char      *osk_path_target;    /* borrowed pointer; NOT owned */
} AppInput;

/* ---------------------------------------------------------------------------
 * AppClipboard — clipboard state (copy/cut list).
 * ---------------------------------------------------------------------------
 */
typedef struct {
    Clipboard clip;
} AppClipboard;

/* ---------------------------------------------------------------------------
 * AppDiag — debug/logging state.
 *
 * debug_log_file is opened at boot (--logfile) and fclose'd last in
 * shutdown; it is the last resource closed in the teardown sequence.
 * ---------------------------------------------------------------------------
 */
typedef struct {
    bool  debug_mode;
    FILE *debug_log_file;          /* owned; opened at boot, fclose'd last */
} AppDiag;

/* Settings page state; defined and owned by settings.c. */
typedef struct SettingsState SettingsState;

/* Disk info modal and scan state; defined and owned by diskinfo.c. */
typedef struct DiskinfoState DiskinfoState;

/* Paste modal and thread state; defined and owned by paste.c. */
typedef struct PasteState PasteState;

/* Modal overlay state; defined and owned by dialogs.c. */
typedef struct DialogsState DialogsState;

/* Context menu state; defined and owned by menu.c. */
typedef struct MenuState MenuState;

/* ---------------------------------------------------------------------------
 * AppContext — the single owned application context.
 *
 * The instance is defined at file scope in main.c (g_app), so it lasts for the
 * whole program and starts zero-initialised.
 * ---------------------------------------------------------------------------
 */
typedef struct AppContext {
    AppConfigState   config;
    AppExplorerState explorer;
    AppRender        render;
    AppInput         input;
    AppClipboard     clipboard;
    AppDiag          diag;
    DiskinfoState   *diskinfo;     /* diskinfo_init() .. diskinfo_shutdown() */
    SettingsState   *settings;     /* settings_init() .. settings_shutdown() */
    PasteState      *paste;        /* paste_init() .. paste_shutdown() */
    DialogsState    *dialogs;      /* dialogs_init() .. dialogs_shutdown() */
    MenuState       *menu;         /* menu_init() .. menu_shutdown() */
} AppContext;

/* The two services main.c provides to the modules. */

/* Debug log, to stdout and the log file; silent unless --debug or --logfile. */
void vtree_log(const char *fmt, ...);

/* Recompute the logical screen size from cfg.rotation, recreate the rotation
 * render target to match and restore the window's size and position. */
void app_apply_rotation(AppContext *ctx);

#endif /* APPCONTEXT_H */
