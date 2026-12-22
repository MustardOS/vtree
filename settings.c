// settings.c — tabbed settings page
#include "settings.h"
#include "config.h"
#include "fileop.h"
#include "fonts.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "settings_layout.h"
#include "settings_tabs.h"
#include "text_fit.h"
#include "ui_audio.h"
#include "ui_draw.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { STYPE_PRESET, STYPE_FONT, STYPE_INT, STYPE_ACTION,
               STYPE_BOOL, STYPE_KEYBIND, STYPE_PATH, STYPE_CYCLE, STYPE_LANG,
               STYPE_FONTSIZE,   // a font size (role in SettingDef.step): shows the size in use, auto or an override
               STYPE_SCREENDIM   // the physical screen width (step 0) or height (1): the explicit value, else the detected size
} SettingType;
typedef struct {
    const char *label;
    SettingType type;
    int  *int_ptr;
    bool *bool_ptr;
    SDL_GameControllerButton *btn_ptr;
    char *str_ptr;
    int   step, lo, hi;
    const char **opts;  // STYPE_CYCLE: option label array; hi = count
} SettingDef;

// Row counts, group headings and the row order are in settings_tabs.h (shared
// with the tests); settings_init() checks the tables below against it.
static const char *rotation_opts[] = { "Settings_RotNone", "Settings_Rot90", "Settings_Rot180", "Settings_Rot270" };

// Pending key bindings — edited in-session, only written to cfg on explicit Save.
// Prevents live rebinding from locking the user out of settings mid-session.
typedef struct {
    SDL_GameControllerButton k_confirm, k_back, k_menu, k_mark;
    SDL_GameControllerButton k_pgup, k_pgdn;
    SDL_GameControllerButton k_menu2;
    SDL_GameControllerButton osk_k_type, osk_k_bksp, osk_k_shift;
    SDL_GameControllerButton osk_k_cancel, osk_k_toggle, osk_k_ins;
} PendingKeys;

#define PENDING_GENERAL_COUNT 7
#define PENDING_OSK_COUNT     6

struct SettingsState {
    // Row tables; their pointers refer to ctx->config.cfg and pending_keys.
    SettingDef  general_defs[GENERAL_ROWS];
    SettingDef  display_defs[DISPLAY_ROWS];
    SettingDef  keys_defs[KEYS_ROWS];
    int         nrows[SETTINGS_TAB_COUNT];          // rows in use (a hidden row is left out)

    int        index;                              // selected row
    int         tab;
    int         tab_indices[SETTINGS_TAB_COUNT];    // row remembered per tab

    PendingKeys pending_keys;
    // Per-group pointer arrays for duplicate detection.
    // General and OSK keys are checked independently — cross-group sharing is fine
    // (e.g. Confirm and OSK: Type Key can both be A).
    SDL_GameControllerButton *pending_general_ptrs[PENDING_GENERAL_COUNT];
    SDL_GameControllerButton *pending_osk_ptrs[PENDING_OSK_COUNT];

    bool        dirty;                  // unsaved changes pending
    bool        save_prompt;            // "save before close?" modal active
    int         save_prompt_sel;        // 0=Save, 1=Discard
    Uint32      save_toast;             // non-zero until toast expires
    char        toast_msg[64];

    AppConfig   cfg_snapshot;           // cfg state at settings open (for discard)
    int         snapshot_theme_idx;     // current_named_theme at settings open
    char        snapshot_font[MAX_PATH];  // fonts_selected_path() at settings open
    int         snapshot_lang_idx;      // lang_current_index() at settings open

    // Derived render state (main thread only, rebuilt when its key differs).  The
    // page is drawn at the logical size it had when it was opened (view_w/view_h),
    // not at the Screen Width/Height being edited, so it cannot jump while they change.
    int         view_w, view_h;
    SettingsLayout layout;              // for view_w x view_h and the footer height
    bool        layout_valid;
    int         layout_footer;
    int         layout_list, layout_header, layout_menu;   // the font sizes in use it was made for
    unsigned    layout_main_gen;                           // and the main fonts' generation
    unsigned    fit_set_gen, fit_main_gen, fit_osk_gen, fit_epoch;   // font generations the text-fit cache was last used at
    unsigned    layout_set_gen;                          // and the small fonts' (the heading font's height)
    SettingsPalette palette;            // for palette_theme
    Theme       palette_theme;
    bool        palette_valid;
    SettingsItem items[SETTINGS_TAB_COUNT][SET_MAX_ITEMS];   // headings and rows of each tab
    int         nitems[SETTINGS_TAB_COUNT];
    int         top[SETTINGS_TAB_COUNT];                    // first visible item per tab
    // Ellipsised texts and their widths (text_fit.h), 128 slots (about 68 KB).  One
    // frame needs at most about 50 distinct (text, width) pairs: title 2, tabs 8 (two
    // badge texts, three labels at the full width and again at the slot width), at
    // most 15 visible rows x 2 (label, value) + 3 headings = 33 (a tab has at most
    // 17 items, so even List 8 on 1080p shows no more), the save prompt 5, the toast
    // 2.  Moving between the three tabs adds up to about 3 x 33 + 15 = 115 distinct
    // pairs over a few frames, so 128 slots keep every tab cached and a font-size
    // change (which makes every pair new) refills it without thrashing within a frame.
    TextFitCache fit;

    bool        listening;              // waiting for next button press to bind
    SDL_GameControllerButton *listen_target;    // borrowed; into pending_keys
};

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------
bool settings_init(AppContext *ctx) {
    SettingsState *st = calloc(1, sizeof(*st));
    if (!st) return false;
    AppConfig *cfg = &ctx->config.cfg;
    PendingKeys *pk = &st->pending_keys;

    const SettingDef general[] = {
        { "Settings_Language",     STYPE_LANG,  NULL, NULL, NULL, NULL,                         0, 0, 0, NULL },
        { "Settings_ShowHidden",   STYPE_BOOL,  NULL, &cfg->show_hidden,   NULL, NULL,           0, 0, 0, NULL },
        { "Settings_SinglePane",       STYPE_BOOL,  NULL, &cfg->single_pane,        NULL, NULL, 0, 0, 0, NULL },
        { "Settings_PasteToOpposite",  STYPE_BOOL,  NULL, &cfg->paste_to_opposite,  NULL, NULL, 0, 0, 0, NULL },
        { "Settings_TwoMenuMode",  STYPE_BOOL,  NULL, &cfg->two_menu_mode, NULL, NULL,           0, 0, 0, NULL },
        { "Settings_RememberDirs", STYPE_BOOL,  NULL, &cfg->remember_dirs, NULL, NULL,           0, 0, 0, NULL },
        { "Settings_StartLeft",    STYPE_PATH,  NULL, NULL, NULL, cfg->start_left,               0, 0, 0, NULL },
        { "Settings_StartRight",   STYPE_PATH,  NULL, NULL, NULL, cfg->start_right,              0, 0, 0, NULL },
        { "Settings_ExecScripts",  STYPE_BOOL,  NULL, &cfg->exec_scripts,  NULL, NULL,           0, 0, 0, NULL },
        { "Settings_UISounds",     STYPE_BOOL,  NULL, &cfg->ui_sounds,     NULL, NULL,           0, 0, 0, NULL },
        { "Settings_SaveConfig",   STYPE_ACTION,NULL, NULL, NULL, NULL,                         0, 0, 0, NULL },
        { "Settings_Close",        STYPE_ACTION,NULL, NULL, NULL, NULL,                         0, 0, 0, NULL },
    };
    const SettingDef display[] = {
        { "Settings_Rotation",     STYPE_CYCLE,  &cfg->rotation,         NULL, NULL, NULL, 0, 0,    4, rotation_opts },
        { "Settings_ScreenWidth",  STYPE_SCREENDIM, NULL, NULL, NULL, NULL, 0, 0, 0 },
        { "Settings_ScreenHeight", STYPE_SCREENDIM, NULL, NULL, NULL, NULL, 1, 0, 0 },
        { "Settings_ThemePreset",  STYPE_PRESET, NULL,                  NULL, NULL, NULL, 0, 0,    0    },
        { "Settings_TintIcons",    STYPE_BOOL,   NULL, &cfg->tint_icons,  NULL, NULL, 0, 0,    0    },
        { "Settings_FontFile",     STYPE_FONT,   NULL,                  NULL, NULL, NULL, 0, 0,    0   },
        { "Settings_ShowSystemFonts", STYPE_BOOL, NULL, &cfg->show_system_fonts, NULL, NULL, 0, 0, 0 },
        { "Settings_FontList",     STYPE_FONTSIZE, NULL, NULL, NULL, NULL, UI_FONT_LIST,   0, 0 },
        { "Settings_FontHeader",   STYPE_FONTSIZE, NULL, NULL, NULL, NULL, UI_FONT_HEADER, 0, 0 },
        { "Settings_FontFooter",   STYPE_FONTSIZE, NULL, NULL, NULL, NULL, UI_FONT_FOOTER, 0, 0 },
        { "Settings_FontMenu",     STYPE_FONTSIZE, NULL, NULL, NULL, NULL, UI_FONT_MENU,   0, 0 },
        { "Settings_SaveConfig",   STYPE_ACTION, NULL,                  NULL, NULL, NULL, 0,  0,    0    },
        { "Settings_Close",        STYPE_ACTION, NULL,                  NULL, NULL, NULL, 0,  0,    0    },
    };
    const SettingDef keys[] = {
        { "Settings_KeyConfirm", STYPE_KEYBIND, NULL, NULL, &pk->k_confirm,    NULL, 0, 0, 0 },
        { "Settings_KeyBack",    STYPE_KEYBIND, NULL, NULL, &pk->k_back,       NULL, 0, 0, 0 },
        { "Settings_KeyMenu",    STYPE_KEYBIND, NULL, NULL, &pk->k_menu,       NULL, 0, 0, 0 },
        { "Settings_KeyMenu2",   STYPE_KEYBIND, NULL, NULL, &pk->k_menu2,      NULL, 0, 0, 0 },
        { "Settings_KeyMark",    STYPE_KEYBIND, NULL, NULL, &pk->k_mark,       NULL, 0, 0, 0 },
        { "Settings_KeyPageUp",  STYPE_KEYBIND, NULL, NULL, &pk->k_pgup,       NULL, 0, 0, 0 },
        { "Settings_KeyPageDown",STYPE_KEYBIND, NULL, NULL, &pk->k_pgdn,       NULL, 0, 0, 0 },
        { "Settings_OskType",    STYPE_KEYBIND, NULL, NULL, &pk->osk_k_type,   NULL, 0, 0, 0 },
        { "Settings_OskBksp",    STYPE_KEYBIND, NULL, NULL, &pk->osk_k_bksp,   NULL, 0, 0, 0 },
        { "Settings_OskShift",   STYPE_KEYBIND, NULL, NULL, &pk->osk_k_shift,  NULL, 0, 0, 0 },
        { "Settings_OskCancel",  STYPE_KEYBIND, NULL, NULL, &pk->osk_k_cancel, NULL, 0, 0, 0 },
        { "Settings_OskToggle",  STYPE_KEYBIND, NULL, NULL, &pk->osk_k_toggle, NULL, 0, 0, 0 },
        { "Settings_OskInsOvr",  STYPE_KEYBIND, NULL, NULL, &pk->osk_k_ins,    NULL, 0, 0, 0 },
        { "Settings_SaveConfig", STYPE_ACTION,  NULL, NULL, NULL,              NULL, 0, 0, 0 },
        { "Settings_Close",      STYPE_ACTION,  NULL, NULL, NULL,              NULL, 0, 0, 0 },
    };
    /* Fail the build if a table and its row count disagree. */
    typedef char general_rows_match[sizeof(general) == sizeof(st->general_defs) ? 1 : -1];
    typedef char display_rows_match[sizeof(display) == sizeof(st->display_defs) ? 1 : -1];
    typedef char keys_rows_match[sizeof(keys) == sizeof(st->keys_defs) ? 1 : -1];
    (void)sizeof(general_rows_match);
    (void)sizeof(display_rows_match);
    (void)sizeof(keys_rows_match);
    memcpy(st->general_defs, general, sizeof(general));
    memcpy(st->display_defs, display, sizeof(display));
    memcpy(st->keys_defs, keys, sizeof(keys));

    // The tables must be the rows settings_tabs.h says, in its order (the tests
    // check that header; this ties the page to it)
    {
        const struct { const SettingDef *defs; const char *const *labels; int nrows; } tabs[SETTINGS_TAB_COUNT] = {
            { st->general_defs, general_labels, GENERAL_ROWS },
            { st->display_defs, display_labels, DISPLAY_ROWS },
            { st->keys_defs,    keys_labels,    KEYS_ROWS },
        };
        for (int t = 0; t < SETTINGS_TAB_COUNT; t++)
            for (int r = 0; r < tabs[t].nrows; r++)
                if (strcmp(tabs[t].defs[r].label, tabs[t].labels[r]) != 0) {
                    vtree_log("settings: tab %d row %d is '%s', settings_tabs.h says '%s'\n",
                              t, r, tabs[t].defs[r].label, tabs[t].labels[r]);
                    free(st);
                    return false;
                }
    }

    // The headings and rows of each tab, for the page's layout and scrolling
    {
        const struct { const SettingsGroup *g; int ngroups, nrows; } tabs[SETTINGS_TAB_COUNT] = {
            { general_groups, (int)(sizeof(general_groups) / sizeof(general_groups[0])), GENERAL_ROWS },
            { display_groups, (int)(sizeof(display_groups) / sizeof(display_groups[0])), DISPLAY_ROWS },
            { keys_groups,    (int)(sizeof(keys_groups) / sizeof(keys_groups[0])),       KEYS_ROWS },
        };
        // The longest group table must fit first[]
        typedef char general_fits_first[(sizeof(general_groups) / sizeof(general_groups[0]) <= SET_MAX_ITEMS) ? 1 : -1];
        typedef char display_fits_first[(sizeof(display_groups) / sizeof(display_groups[0]) <= SET_MAX_ITEMS) ? 1 : -1];
        typedef char keys_fits_first[(sizeof(keys_groups) / sizeof(keys_groups[0]) <= SET_MAX_ITEMS) ? 1 : -1];
        (void)sizeof(general_fits_first);
        (void)sizeof(display_fits_first);
        (void)sizeof(keys_fits_first);
        // Without a system font folder there is nothing to show: leave that row out
        int hidden = -1;                        // row of the Display tab
        if (!fonts_system_available()) {
            for (int r = 0; r < DISPLAY_ROWS && hidden < 0; r++)
                if (st->display_defs[r].bool_ptr == &cfg->show_system_fonts) hidden = r;
            if (hidden >= 0)
                memmove(&st->display_defs[hidden], &st->display_defs[hidden + 1],
                        (size_t)(DISPLAY_ROWS - hidden - 1) * sizeof(st->display_defs[0]));
        }
        for (int t = 0; t < SETTINGS_TAB_COUNT; t++) {
            const int cut = t == 1 ? hidden : -1;
            int first[SET_MAX_ITEMS];
            for (int g = 0; g < tabs[t].ngroups; g++)
                first[g] = tabs[t].g[g].first_row - (cut >= 0 && tabs[t].g[g].first_row > cut);
            st->nrows[t] = tabs[t].nrows - (cut >= 0);
            st->nitems[t] = settings_items_build(first, tabs[t].ngroups, st->nrows[t], st->items[t], SET_MAX_ITEMS);
            if (st->nitems[t] < 0) {            // cannot happen: the groups are checked at compile time
                vtree_log("settings: invalid group table for tab %d\n", t);
                free(st);
                return false;
            }
        }
    }

    SDL_GameControllerButton *const general_ptrs[PENDING_GENERAL_COUNT] = {
        &pk->k_confirm, &pk->k_back,
        &pk->k_menu,    &pk->k_mark,
        &pk->k_pgup,    &pk->k_pgdn,
        &pk->k_menu2,
    };
    SDL_GameControllerButton *const osk_ptrs[PENDING_OSK_COUNT] = {
        &pk->osk_k_type,   &pk->osk_k_bksp,
        &pk->osk_k_shift,  &pk->osk_k_cancel,
        &pk->osk_k_toggle, &pk->osk_k_ins,
    };
    memcpy(st->pending_general_ptrs, general_ptrs, sizeof(general_ptrs));
    memcpy(st->pending_osk_ptrs, osk_ptrs, sizeof(osk_ptrs));

    copy_str(st->toast_msg, "Config saved.", sizeof(st->toast_msg));
    st->snapshot_theme_idx = -1;

    ctx->settings = st;
    return true;
}

void settings_shutdown(AppContext *ctx) {
    free(ctx->settings);
    ctx->settings = NULL;
}

// ---------------------------------------------------------------------------
// Rows and pending key bindings
// ---------------------------------------------------------------------------
static SettingDef *tab_defs(SettingsState *st, int *count) {
    switch (st->tab) {
        case 0: *count = st->nrows[0]; return st->general_defs;
        case 1: *count = st->nrows[1]; return st->display_defs;
        case 2: *count = st->nrows[2]; return st->keys_defs;
        default: *count = 0; return NULL;
    }
}

// Move the row cursor by dir (+1 or -1), wrapping, and skipping PasteToOpposite
// while SinglePane greys it out.
static void move_row(AppContext *ctx, int dir) {
    SettingsState *st = ctx->settings;
    int n; tab_defs(st, &n);
    st->index = (st->index + dir + n) % n;
    if (st->tab == 0 && ctx->config.cfg.single_pane &&
        st->general_defs[st->index].bool_ptr == &ctx->config.cfg.paste_to_opposite)
        st->index = (st->index + dir + n) % n;
}

// Returns the group array + count for a given btn_ptr, or NULL if not found.
static SDL_GameControllerButton **pending_group_for(SettingsState *st, SDL_GameControllerButton *target, int *count) {
    for (int i = 0; i < PENDING_GENERAL_COUNT; i++)
        if (st->pending_general_ptrs[i] == target) { *count = PENDING_GENERAL_COUNT; return st->pending_general_ptrs; }
    for (int i = 0; i < PENDING_OSK_COUNT; i++)
        if (st->pending_osk_ptrs[i] == target)     { *count = PENDING_OSK_COUNT;     return st->pending_osk_ptrs; }
    *count = 0; return NULL;
}

static void pending_keys_from_cfg(AppContext *ctx) {
    PendingKeys *pk = &ctx->settings->pending_keys;
    const AppConfig *cfg = &ctx->config.cfg;
    pk->k_confirm    = cfg->k_confirm;
    pk->k_back       = cfg->k_back;
    pk->k_menu       = cfg->k_menu;
    pk->k_mark       = cfg->k_mark;
    pk->k_pgup       = cfg->k_pgup;
    pk->k_pgdn       = cfg->k_pgdn;
    pk->k_menu2      = cfg->k_menu2;
    pk->osk_k_type   = cfg->osk_k_type;
    pk->osk_k_bksp   = cfg->osk_k_bksp;
    pk->osk_k_shift  = cfg->osk_k_shift;
    pk->osk_k_cancel = cfg->osk_k_cancel;
    pk->osk_k_toggle = cfg->osk_k_toggle;
    pk->osk_k_ins    = cfg->osk_k_ins;
}

static bool pending_keys_valid(AppContext *ctx) {
    const PendingKeys *pk = &ctx->settings->pending_keys;
    if (pk->k_confirm    == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->k_back       == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->k_menu       == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->k_mark       == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->k_pgup       == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->k_pgdn       == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (ctx->config.cfg.two_menu_mode && pk->k_menu2 == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_type   == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_bksp   == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_shift  == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_cancel == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_toggle == SDL_CONTROLLER_BUTTON_INVALID) return false;
    if (pk->osk_k_ins    == SDL_CONTROLLER_BUTTON_INVALID) return false;
    return true;
}

static void pending_keys_to_cfg(AppContext *ctx) {
    const PendingKeys *pk = &ctx->settings->pending_keys;
    AppConfig *cfg = &ctx->config.cfg;
    cfg->k_confirm    = pk->k_confirm;
    cfg->k_back       = pk->k_back;
    cfg->k_menu       = pk->k_menu;
    cfg->k_mark       = pk->k_mark;
    cfg->k_pgup       = pk->k_pgup;
    cfg->k_pgdn       = pk->k_pgdn;
    cfg->k_menu2      = pk->k_menu2;
    cfg->osk_k_type   = pk->osk_k_type;
    cfg->osk_k_bksp   = pk->osk_k_bksp;
    cfg->osk_k_shift  = pk->osk_k_shift;
    cfg->osk_k_cancel = pk->osk_k_cancel;
    cfg->osk_k_toggle = pk->osk_k_toggle;
    cfg->osk_k_ins    = pk->osk_k_ins;
}

// Remember the present configuration as the one Discard returns to.
static void take_snapshot(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    st->cfg_snapshot       = ctx->config.cfg;
    st->snapshot_theme_idx = ctx->config.current_named_theme;
    copy_str(st->snapshot_font, fonts_selected_path(), sizeof(st->snapshot_font));
    st->snapshot_lang_idx  = lang_current_index();
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------
// The physical width (which 0) or height (1) the Screen rows show: the one set
// explicitly, else the one detected (else the 640x480 default)
static int screen_dim_shown(const AppConfig *c, int which) {
    const int ex = which == 0 ? c->explicit_w : c->explicit_h;
    const int det = which == 0 ? c->detected_w : c->detected_h;
    return ex > 0 ? ex : det > 0 ? det : (which == 0 ? 640 : 480);
}

static void settings_adjust(AppContext *ctx, int dir) {
    SettingsState *st = ctx->settings;
    AppConfig *cfg = &ctx->config.cfg;
    int n; SettingDef *defs = tab_defs(st, &n);
    if (!defs || st->index >= n) return;
    SettingDef *d = &defs[st->index];
    if (d->type == STYPE_INT && d->int_ptr) {
        int old = *d->int_ptr;
        *d->int_ptr = SDL_clamp(*d->int_ptr + dir * d->step, d->lo, d->hi);
        vtree_log("Setting '%s': %d -> %d\n", d->label, old, *d->int_ptr);
        st->dirty = true;
    } else if (d->type == STYPE_SCREENDIM) {
        // The physical size, as the file has it.  Stepping it makes it explicit; set
        // back to the detected size it is detected again, so Save Config writes 0.
        const bool is_w = d->step == 0;
        int *ex = is_w ? &cfg->explicit_w : &cfg->explicit_h;
        const int detected = is_w ? cfg->detected_w : cfg->detected_h;
        const int old = screen_dim_shown(cfg, d->step);
        // The range always includes the detected size, and a step that would pass over
        // it lands on it, so "detect" (0) can always be reached again
        const int lo = SDL_min(is_w ? 320 : 240, detected > 0 ? detected : 1 << 30);
        const int hi = SDL_max(is_w ? 1920 : 1080, detected);
        int next = SDL_clamp(old + dir * 16, lo, hi);
        if (detected > 0 && ((old < detected && next > detected) || (old > detected && next < detected))) next = detected;
        // A press never moves the value against its direction: a value outside the
        // range (set in the file) just stays until it is pressed back towards the range
        if ((dir > 0 && next < old) || (dir < 0 && next > old)) next = old;
        vtree_log("Setting '%s': %d -> %d\n", d->label, old, next);
        if (next != old) {
            *ex = (detected > 0 && next == detected) ? 0 : next;
            st->dirty = true;
        }
    } else if (d->type == STYPE_FONTSIZE) {
        // The size in use +/- 1 becomes the override; stepping back onto the auto size
        // makes it auto again.  Live: reopen the fonts at once.
        const int role = d->step;
        const int next = ui_font_setting_step(&ctx->render.ui, (UiFontRole)role, dir);
        // A press that leaves the size shown unchanged (at an end of the range, or the
        // stored override is beyond the largest size) changes nothing at all.
        const UiScale *ui = &ctx->render.ui;
        const int next_px = next > 0 ? next : ui->auto_px[role];
        if (next_px != ui->font_px[role] || (next <= 0) != ui->is_auto[role]) {
            const int old = cfg->font_override[role];
            vtree_log("Setting '%s': %d -> %d\n", d->label, old, next);
            cfg->font_override[role] = next;
            if (fonts_reload(ctx)) st->dirty = true;
            else {
                // The fonts would not open at that size: keep what is shown
                cfg->font_override[role] = old;
                vtree_log("Setting '%s': the font would not open at that size; kept\n", d->label);
            }
        }
    } else if (d->type == STYPE_BOOL && d->bool_ptr) {
        if (d->bool_ptr == &cfg->paste_to_opposite && cfg->single_pane) { /* greyed out — no-op */ }
        else {
        *d->bool_ptr = !(*d->bool_ptr);
        vtree_log("Setting '%s': %s\n", d->label, *d->bool_ptr ? "true" : "false");
        st->dirty = true;
        if (d->bool_ptr == &cfg->show_hidden) {
            load_dir(ctx, 0, ctx->explorer.panes[0].current_path);
            load_dir(ctx, 1, ctx->explorer.panes[1].current_path);
        } else if (d->bool_ptr == &cfg->show_system_fonts) {
            fonts_set_system(ctx);
        } else if (d->bool_ptr == &cfg->exec_scripts && cfg->exec_scripts) {
            copy_str(st->toast_msg, tr("Settings_ExecWarning"), sizeof(st->toast_msg));
            st->save_toast = SDL_GetTicks() + 3500;
        }
        } /* end else (not greyed) */
    } else if (d->type == STYPE_CYCLE && d->int_ptr && d->opts) {
        int count = d->hi;
        *d->int_ptr = ((*d->int_ptr) + dir + count) % count;
        vtree_log("Setting '%s': %s\n", d->label, d->opts[*d->int_ptr]);
        st->dirty = true;
    } else if (d->type == STYPE_LANG) {
        int count = lang_count();
        if (count < 1) return;
        lang_set_index((lang_current_index() + dir + count) % count);
        copy_str(cfg->language_name, lang_name(lang_current_index()), sizeof(cfg->language_name));
        lang_reload(ctx);
        destroy_glyph_cache();
        st->dirty = true;
    } else if (d->type == STYPE_PRESET) {
        int n = ctx->config.named_theme_count;
        if (n < 1) return;
        int next = (ctx->config.current_named_theme < 0)
            ? ((dir > 0) ? 0 : n - 1)
            : (ctx->config.current_named_theme + dir + n) % n;
        vtree_log("Theme: %s -> %s\n",
                  ctx->config.current_named_theme >= 0 ? ctx->config.named_themes[ctx->config.current_named_theme].name : "(none)",
                  ctx->config.named_themes[next].name);
        apply_theme_preset(ctx, next); destroy_glyph_cache();
        st->dirty = true;
    } else if (d->type == STYPE_FONT) {
        if (!fonts_cycle(ctx, dir)) return;
        st->dirty = true;
    }
}

// A start directory edited through the keyboard (keyboard.c writes it directly) is a
// pending change like any other; noticed here, wherever the dirty flag is read
static void note_path_edits(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    const AppConfig *c = &ctx->config.cfg;
    if (strcmp(c->start_left, st->cfg_snapshot.start_left) != 0 ||
        strcmp(c->start_right, st->cfg_snapshot.start_right) != 0)
        st->dirty = true;
}

static void settings_do_close(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    note_path_edits(ctx);
    if (st->dirty) {
        // Discard path: restore cfg and UI state to what they were when settings opened
        ctx->config.cfg    = st->cfg_snapshot;
        ctx->config.current_named_theme = st->snapshot_theme_idx;
        fonts_restore(ctx, st->snapshot_font);     // after cfg: the toggle decides the list
        lang_set_index(st->snapshot_lang_idx);
        lang_reload(ctx);
        destroy_glyph_cache();
    }
    // Apply the rotation first: it sets the logical size the fonts are sized for
    app_apply_rotation(ctx);
    if (!fonts_refresh(ctx)) {
        // Nothing reopened: render.ui and the handles were kept as they were.  Make the
        // stored overrides say what is in use.  Normally that is what the page was
        // opened (or last saved) with, so the snapshot's overrides go back exactly as
        // they were (one above font_max stays as it is).  If the snapshot would not give
        // the sizes in use (fonts_open had to fall back to auto sizes), the overrides
        // are taken from the sizes in use instead.
        UiScale from_snapshot;
        // (for the screen size render.ui was made for: a rotation just applied has
        // changed view_w/h, but the handles still in use belong to the old size)
        ui_scale_compute(ctx->render.ui.w, ctx->render.ui.h, st->cfg_snapshot.font_override, &from_snapshot);
        for (int r = 0; r < UI_FONT_ROLES; r++) {
            if (ui_scale_equal(&from_snapshot, &ctx->render.ui)) ctx->config.cfg.font_override[r] = st->cfg_snapshot.font_override[r];
            else ctx->config.cfg.font_override[r] = ctx->render.ui.is_auto[r] ? UI_FONT_AUTO : ctx->render.ui.font_px[r];
        }
        const char *name = fonts_current_name();
        if (name) copy_str(ctx->config.cfg.font_path, name, sizeof(ctx->config.cfg.font_path));
    }
    st->dirty         = false;
    st->save_prompt   = false;
    st->listening     = false;
    st->listen_target = NULL;
    ctx->explorer.current_mode = MODE_EXPLORER;
}

// Apply the pending keys and write the configuration.  If it cannot be written,
// say so and leave the settings unsaved, so that closing still asks and Discard
// still goes back.
static bool settings_save(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    pending_keys_to_cfg(ctx);
    bool ok = save_config(ctx);
    if (ok) take_snapshot(ctx);
    st->dirty      = !ok;
    st->save_toast = SDL_GetTicks() + (ok ? 1800 : 3500);
    copy_str(st->toast_msg, tr(ok ? "Settings_Saved" : "Settings_SaveFailed"), sizeof(st->toast_msg));
    return ok;
}

static void settings_confirm(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    int n; SettingDef *defs = tab_defs(st, &n);
    if (!defs || st->index >= n) return;
    SettingDef *d = &defs[st->index];

    if (d->type == STYPE_ACTION) {
        if (st->index == n - 2) {  // Save Config
            if (!pending_keys_valid(ctx)) {
                copy_str(st->toast_msg, tr("Settings_UnsetKey"), sizeof(st->toast_msg));
                st->save_toast = SDL_GetTicks() + 1800;
                return;
            }
            settings_save(ctx);
        } else if (st->index == n - 1) {  // Close
            note_path_edits(ctx);
            if (st->dirty) { st->save_prompt = true; st->save_prompt_sel = 0; }
            else             settings_do_close(ctx);
        }
    } else if (d->type == STYPE_BOOL && d->bool_ptr) {
        settings_adjust(ctx, 1);  // toggle
    } else if (d->type == STYPE_CYCLE || d->type == STYPE_LANG) {
        settings_adjust(ctx, 1);  // cycle forward
    } else if (d->type == STYPE_KEYBIND && d->btn_ptr && !ctx->config.cfg.keyboard_mode) {
        st->listening     = true;
        st->listen_target = d->btn_ptr;
    } else if (d->type == STYPE_PATH && d->str_ptr) {
        if (!ctx->config.cfg.remember_dirs)
            osk_enter_path(ctx, d->str_ptr, d->str_ptr);
    }
}

static void settings_try_close(AppContext *ctx) {   // called from B/back button
    SettingsState *st = ctx->settings;
    note_path_edits(ctx);
    if (st->dirty) { st->save_prompt = true; st->save_prompt_sel = 0; }
    else             settings_do_close(ctx);
}

// ---------------------------------------------------------------------------
// Entry and input
// ---------------------------------------------------------------------------
void settings_open(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    take_snapshot(ctx);
    pending_keys_from_cfg(ctx);
    st->tab = 0;
    st->tab_indices[0] = st->tab_indices[1] = st->tab_indices[2] = 0;
    st->index = 0; ctx->explorer.current_mode = MODE_SETTINGS;
    // Display state: draw at the size the page opened with, from the top
    // (clamped as the layout clamps, so the cached layout always matches the view)
    st->view_w = SDL_clamp(ctx->config.cfg.screen_w, 0, SET_DIM_MAX);
    st->view_h = SDL_clamp(ctx->config.cfg.screen_h, 0, SET_DIM_MAX);
    st->layout_valid = false;
    st->top[0] = st->top[1] = st->top[2] = 0;
}

// The "save before close?" modal.
static void handle_save_prompt(AppContext *ctx, SDL_GameControllerButton btn) {
    SettingsState *st = ctx->settings;
    const AppConfig *cfg = &ctx->config.cfg;
    if (btn == cfg->k_back || btn == cfg->k_menu) {
        st->save_prompt = false;  // cancel prompt, stay in settings
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP || btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
        st->save_prompt_sel = 0;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
        st->save_prompt_sel = 1;
    } else if (btn == cfg->k_confirm) {
        if (st->save_prompt_sel == 0 && !pending_keys_valid(ctx)) {
            st->save_prompt = false;
            copy_str(st->toast_msg, tr("Settings_UnsetKey"), sizeof(st->toast_msg));
            st->save_toast = SDL_GetTicks() + 1800;
        } else if (st->save_prompt_sel == 0 && !settings_save(ctx)) {
            st->save_prompt = false;   // stay, with the failure toast
        } else {
            settings_do_close(ctx);
        }
    }
}

// The press that follows choosing a keybind row.
static void handle_keybind_capture(AppContext *ctx, SDL_GameControllerButton btn) {
    SettingsState *st = ctx->settings;
    // Check for duplicate within the same binding group only
    bool conflict = false;
    int grp_n; SDL_GameControllerButton **grp = pending_group_for(st, st->listen_target, &grp_n);
    for (int _i = 0; grp && _i < grp_n; _i++) {
        if (grp[_i] != st->listen_target && *grp[_i] == btn) {
            conflict = true;
            break;
        }
    }
    if (conflict) {
        copy_str(st->toast_msg, tr("Settings_AlreadyBound"), sizeof(st->toast_msg));
        st->save_toast = SDL_GetTicks() + 1800;
    } else if (st->listen_target) {
        *st->listen_target = btn;
        st->dirty = true;
        vtree_log("Keybind -> %s\n", SDL_GameControllerGetStringForButton(btn));
    }
    st->listening     = false;
    st->listen_target = NULL;
}

// Move step tabs to the right (wrapping), restoring that tab's row.
static void switch_tab(AppContext *ctx, unsigned step) {
    SettingsState *st = ctx->settings;
    st->tab_indices[st->tab] = st->index;
    // Unsigned, so that the compiler can see the subscript stays in range.
    st->tab = (int)(((unsigned)st->tab + step) % SETTINGS_TAB_COUNT);
    int n; tab_defs(st, &n);
    st->index = SDL_clamp(st->tab_indices[st->tab], 0, n - 1);
    ui_sound_tab(ctx);
}

static bool row_greyed(const SettingsState *st, const AppConfig *cfg, const SettingDef *d);

// Whether the Y button clears the selected row now: the Keys tab, a key-binding row with a button to clear, the
// row not greyed, no button being awaited and no save prompt.  The handler and the footer's "Clear" hint both use
// this, so the hint is shown exactly when Y does something.
static bool clear_allowed(const SettingsState *st, const AppConfig *cfg, const SettingDef *defs, int n) {
    return st->tab == 2 && !st->save_prompt && !st->listening && st->index >= 0 && st->index < n &&
           defs[st->index].type == STYPE_KEYBIND && defs[st->index].btn_ptr && !row_greyed(st, cfg, &defs[st->index]);
}

bool settings_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    SettingsState *st = ctx->settings;
    if (st->save_prompt) {
        handle_save_prompt(ctx, btn);
    } else if (st->listening) {
        handle_keybind_capture(ctx, btn);
    } else {
        if (btn == ctx->config.cfg.k_back) {
            ui_sound_back(ctx);
            settings_try_close(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
            switch_tab(ctx, SETTINGS_TAB_COUNT - 1);
        } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
            switch_tab(ctx, 1);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
            move_row(ctx, -1);
            ui_sound_navigate(ctx);
            return true;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
            move_row(ctx, +1);
            ui_sound_navigate(ctx);
            return true;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
            settings_adjust(ctx, -1);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
            settings_adjust(ctx, +1);
        } else if (btn == ctx->config.cfg.k_confirm) {
            ui_sound_confirm(ctx);
            settings_confirm(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_Y) {
            int tab_n2; SettingDef *defs2 = tab_defs(st, &tab_n2);
            if (clear_allowed(st, &ctx->config.cfg, defs2, tab_n2)) {
                *defs2[st->index].btn_ptr = SDL_CONTROLLER_BUTTON_INVALID;
                st->dirty = true;
                vtree_log("Keybind cleared\n");
            }
        }
    }
    return false;
}

void settings_handle_repeat(AppContext *ctx, SDL_GameControllerButton btn) {
    if      (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)   move_row(ctx, -1);
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) move_row(ctx, +1);
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------

// ---- Text fitting ----------------------------------------------------------

#define FIT_SRC_LEN TEXT_FIT_SRC_LEN
#define FIT_OUT_LEN TEXT_FIT_OUT_LEN

static int utf8_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

// The measurer for the fitter: the width of s in the font (0 for a failed measure)
static int measure_ttf(void *user, const char *s) {
    int w = 0;
    if (!user || TTF_SizeUTF8((TTF_Font *)user, s, &w, NULL) != 0) return -1;   // failed: not cached
    return w;
}

// src fitted to max_w pixels (the fitting and the cache are text_fit.c), copied to
// out (FIT_OUT_LEN bytes); returns its width.  Measures only on a cache miss.
// keep_end: the ellipsis goes at the start, keeping the end (paths).
static int fit_text(SettingsState *st, TTF_Font *f, const char *src, int max_w, bool keep_end, char *out) {
    // The page draws with the main handles and the small set: a change of either
    // makes the cached measurements stale
    // (the two generations are compared separately; the cache sees one epoch number
    // that moves whenever either does)
    // (the keyboard's fonts too, as in ui_fit_text: a handle address may be reused when they are reopened)
    const unsigned sg = fonts_small_generation(), mg = fonts_main_generation(), og = fonts_osk_generation();
    if (st->fit_set_gen != sg || st->fit_main_gen != mg || st->fit_osk_gen != og) {
        st->fit_set_gen = sg; st->fit_main_gen = mg; st->fit_osk_gen = og;
        st->fit_epoch++;
    }
    return text_fit_cached(&st->fit, f, st->fit_epoch, render_frame_count(),
                           src, max_w, keep_end, measure_ttf, f, out);
}

// ---- Layout, palette, fonts ------------------------------------------------

// The height of a font (0 for none: the layout then estimates it)
static int font_h(TTF_Font *f) { return f ? TTF_FontHeight(f) : 0; }

// The layout for the size the page was opened at, from the cache
static const SettingsLayout *current_layout(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    const AppConfig *cfg = &ctx->config.cfg;
    if (st->view_w <= 0 || st->view_h <= 0) {        // not opened through settings_open
        st->view_w = SDL_clamp(cfg->screen_w, 0, SET_DIM_MAX);
        st->view_h = SDL_clamp(cfg->screen_h, 0, SET_DIM_MAX);
        st->layout_valid = false;
    }
    int footer = ui_footer_bar_h(ctx);
    // The page is built from the heights of the main fonts at the sizes in use, so
    // key on those sizes and on the main fonts' generation (a font file change)
    const UiScale *ui = &ctx->render.ui;
    const int px_l = ui->font_px[UI_FONT_LIST], px_h = ui->font_px[UI_FONT_HEADER], px_m = ui->font_px[UI_FONT_MENU];
    const unsigned main_gen = fonts_main_generation();
    if (!st->layout_valid || st->layout_footer != footer || st->layout.w != st->view_w || st->layout.h != st->view_h ||
        st->layout_list != px_l || st->layout_header != px_h || st->layout_menu != px_m ||
        st->layout_main_gen != main_gen || st->layout_set_gen != fonts_small_generation()) {
        static int logged_w = -1, logged_h = -1;       // "does not fit" is logged once per size
        const SettingsFonts fonts = {
            px_l, px_h, px_m,
            font_h(ctx->render.font_list), font_h(ctx->render.font_header), font_h(ctx->render.font_menu),
            font_h(ctx->render.font_small[FONT_SMALL_HEAD])   // 0 (estimated) until ui_frame_prepare opens it
        };
        settings_layout_compute(st->view_w, st->view_h, footer, ui_scale_len(ui, 12), &fonts, &st->layout);
        st->layout_footer = footer;
        st->layout_list = px_l; st->layout_header = px_h; st->layout_menu = px_m;
        st->layout_main_gen = main_gen;
        st->layout_set_gen = fonts_small_generation();
        st->layout_valid = true;
        if (!st->layout.fits && (logged_w != st->view_w || logged_h != st->view_h)) {
            logged_w = st->view_w; logged_h = st->view_h;
            vtree_log("Settings: the page does not fit %dx%d at these font sizes, drawing it clipped\n", st->view_w, st->view_h);
        }
    }
    return &st->layout;
}

// Bring the derived render state up to date for the coming frame: the layout for
// the size the page was opened at.  The small fonts it measures are kept open by
// ui_frame_prepare(), which the main loop runs first, so that the heading band
// follows the heading font's measured height.
void settings_prepare(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    if (!st) return;
    note_path_edits(ctx);
    current_layout(ctx);
}

// ---- Drawing ---------------------------------------------------------------

static void fill_rect(SDL_Renderer *r, const SDL_Rect *rc, SDL_Color c) {
    if (rc->w <= 0 || rc->h <= 0) return;
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
    SDL_RenderFillRect(r, rc);
}

// Text vertically centred in a band starting at y, h high
static void text_in_band(TTF_Font *f, const char *s, int x, int y, int h, SDL_Color c) {
    draw_txt(f, s, x, y + (h - font_h(f)) / 2, c);
}

// Is this row greyed?  (Today's rule, unchanged.)
static bool row_greyed(const SettingsState *st, const AppConfig *cfg, const SettingDef *d) {
    return (d->type == STYPE_PATH && cfg->remember_dirs) ||
           (d->btn_ptr == &st->pending_keys.k_menu2 && !cfg->two_menu_mode) ||
           (d->type == STYPE_KEYBIND && cfg->keyboard_mode) ||
           (d->bool_ptr == &cfg->paste_to_opposite && cfg->single_pane);
}

static SettingsKind row_kind(const SettingDef *d) {
    switch (d->type) {
    case STYPE_BOOL:    return SET_KIND_TOGGLE;
    case STYPE_PRESET:  return SET_KIND_PRESET;
    case STYPE_PATH:    return SET_KIND_PATH;
    case STYPE_KEYBIND: return SET_KIND_KEYBIND;
    case STYPE_ACTION:  return SET_KIND_ACTION;
    default:            return SET_KIND_VALUE;      // int, cycle, language, font
    }
}

typedef struct {
    AppContext *ctx;
    SettingsState *st;
    const SettingsLayout *L;
    const SettingsPalette *P;
    // Rows and values use the List font, the title and version the Header font, tabs,
    // prompt and toast the Menu font (the main handles); the three small ones (keybind
    // badges, group headings, L1/R1 badges) are opened by settings_prepare (the footer
    // font if they are not)
    TTF_Font *f_row, *f_row_small, *f_title, *f_head_small, *f_menu, *f_menu_small;
} DrawEnv;

// One row of the list at y (row_h high): background, label, and the value by kind
static void draw_row(const DrawEnv *e, const SettingDef *d, int y, bool selected) {
    AppContext *ctx = e->ctx;
    SDL_Renderer *rend = ctx->render.renderer;
    const AppConfig *cfg = &ctx->config.cfg;
    const SettingsLayout *L = e->L;
    const SettingsPalette *P = e->P;
    SettingsState *st = e->st;
    const bool greyed = row_greyed(st, cfg, d);
    const SettingsKind kind = row_kind(d);
    const SDL_Color c_text = selected ? (greyed ? P->sel_dim : P->sel_text) : (greyed ? P->dim : P->text);
    const SDL_Color c_accent = selected ? P->sel_accent : P->accent;

    if (selected) {
        SDL_Rect row = { 0, y, L->fill_r, L->row_h - L->row_gap };
        fill_rect(rend, &row, P->sel_fill);
        SDL_Rect bar = { 0, y, L->bar_w, L->row_h - L->row_gap };
        fill_rect(rend, &bar, P->sel_accent);
    }

    char lbl[FIT_OUT_LEN];
    if (kind == SET_KIND_ACTION) {                     // a label centred across the row
        const int inner = L->value_r - L->text_x;
        int lw = fit_text(st, e->f_row, tr(d->label), inner, false, lbl);
        if (selected) {
            SDL_Rect btn = { L->text_x, y + (L->row_h - L->action_h) / 2, inner, L->action_h };
            ui_stroke_round_rect(ctx, &btn, L->action_r, L->action_border, P->sel_accent);
        }
        text_in_band(e->f_row, lbl, L->text_x + (inner - lw) / 2, y, L->row_h, selected ? P->sel_text : P->text);
        return;
    }

    // The value text for the kinds that have one
    char val[MAX_LANG_VAL_LEN] = "";
    const char *src = val;
    bool listen_here = false;
    if (d->type == STYPE_INT && d->int_ptr) {
        snprintf(val, sizeof(val), "%d", *d->int_ptr);
    } else if (d->type == STYPE_SCREENDIM) {
        snprintf(val, sizeof(val), "%d", screen_dim_shown(cfg, d->step));
    } else if (d->type == STYPE_FONTSIZE) {
        // The size in use; "(auto)" after it while it follows the screen.  The
        // translation holds one %d token, replaced here without ever being used as a
        // printf format (ui_font_size_text falls back to "<px> (auto)" for anything else).
        const UiScale *ui = &ctx->render.ui;
        const int px = ui->font_px[d->step];
        if (ui->is_auto[d->step]) ui_font_size_text(val, sizeof(val), tr("Settings_FontSizeAuto"), px);
        else                      snprintf(val, sizeof(val), "%d", px);
    } else if (d->type == STYPE_PRESET) {
        if (ctx->config.current_named_theme >= 0 && ctx->config.current_named_theme < ctx->config.named_theme_count)
            snprintf(val, sizeof(val), "%s", ctx->config.named_themes[ctx->config.current_named_theme].name);
        else
            snprintf(val, sizeof(val), "%s", tr("Settings_Custom"));
    } else if (d->type == STYPE_FONT) {
        const char *name = fonts_current_display_name();
        snprintf(val, sizeof(val), "%s", name ? name : cfg->font_path);
    } else if (d->type == STYPE_CYCLE && d->int_ptr && d->opts) {
        int idx = *d->int_ptr;
        if (idx >= 0 && idx < d->hi) snprintf(val, sizeof(val), "%s", tr(d->opts[idx]));
    } else if (d->type == STYPE_LANG) {
        snprintf(val, sizeof(val), "%s", lang_count() > 0 ? lang_name(lang_current_index()) : "English");
    } else if (d->type == STYPE_KEYBIND && d->btn_ptr) {
        listen_here = st->listening && st->listen_target == d->btn_ptr;
        snprintf(val, sizeof(val), "%s", listen_here ? tr("Settings_PressButton") : btn_label(ctx, *d->btn_ptr));
    } else if (d->type == STYPE_PATH && d->str_ptr) {
        // Only the end of a long path is looked at: the last 255 bytes, from a character start
        src = d->str_ptr;
        size_t plen = strlen(src);
        if (plen > FIT_SRC_LEN - 1) {
            src += plen - (FIT_SRC_LEN - 1);
            while (*src && utf8_cont(*src)) src++;
        }
    }

    // Fit the value to its room, then split the row from the measured width
    char vtext[FIT_OUT_LEN] = "";
    int vw = 0;
    TTF_Font *vfont = kind == SET_KIND_KEYBIND ? e->f_row_small : e->f_row;
    if (kind != SET_KIND_TOGGLE)
        vw = fit_text(st, vfont, src, settings_value_cap(L, kind), kind == SET_KIND_PATH, vtext);
    SettingsRowSplit sp;
    settings_row_split(L, kind, vw, &sp);

    fit_text(st, e->f_row, tr(d->label), sp.label_max, false, lbl);
    text_in_band(e->f_row, lbl, L->text_x, y, L->row_h, c_text);

    const int cy = y + L->row_h / 2;
    switch (kind) {
    case SET_KIND_TOGGLE: {
        const bool on = d->bool_ptr && *d->bool_ptr;
        SDL_Rect track = { sp.toggle_x, cy - L->toggle_h / 2, L->toggle_w, L->toggle_h };
        ui_fill_round_rect(ctx, &track, L->toggle_h / 2, greyed ? P->track_grey : (on ? P->track_on : P->track_off));
        const int kd = L->toggle_h - 2 * L->knob_pad;
        SDL_Rect knob = { on ? track.x + track.w - L->knob_pad - kd : track.x + L->knob_pad, track.y + L->knob_pad, kd, kd };
        ui_fill_round_rect(ctx, &knob, kd / 2, greyed ? P->knob_grey : (on ? P->knob_on : P->knob_off));
        break;
    }
    case SET_KIND_PRESET:
    case SET_KIND_VALUE:
        text_in_band(e->f_row, vtext, sp.value_x, y, L->row_h, c_text);
        if (selected && !greyed) {
            SDL_Rect lb = { sp.chev_left_x, cy - L->chev_h / 2, L->chev_w, L->chev_h };
            SDL_Rect rb = { sp.chev_right_x, cy - L->chev_h / 2, L->chev_w, L->chev_h };
            ui_draw_chevron(ctx, &lb, L->chev_stroke, false, c_accent);
            ui_draw_chevron(ctx, &rb, L->chev_stroke, true, c_accent);
        }
        if (kind == SET_KIND_PRESET) {
            const Theme *t = &cfg->theme;
            const SDL_Color sw[5] = { t->bg, t->header_bg, t->link, t->highlight_bg, t->marked };
            for (int i = 0; i < 5; i++) {
                SDL_Rect r = { sp.swatch_x + i * (L->swatch_w + L->sw_gap), cy - L->swatch_h / 2, L->swatch_w, L->swatch_h };
                fill_rect(rend, &r, sw[i]);
                ui_draw_border(ctx, &r, L->rule_thick, P->swatch_edge);
            }
        }
        break;
    case SET_KIND_PATH:
        text_in_band(e->f_row, vtext, sp.value_x, y, L->row_h, c_text);
        break;
    case SET_KIND_KEYBIND: {
        SDL_Rect badge = { sp.badge_x, cy - L->badge_h / 2, sp.badge_w, L->badge_h };
        SDL_Color oc = listen_here ? P->listen : (greyed ? (selected ? P->sel_dim : P->dim) : (selected ? P->sel_text : P->dim));
        ui_stroke_round_rect(ctx, &badge, L->badge_r, L->rule_thick, oc);
        text_in_band(e->f_row_small, vtext, sp.value_x, y, L->row_h, listen_here ? P->listen : c_text);
        break;
    }
    case SET_KIND_ACTION:
        break;
    }
}

void settings_draw(AppContext *ctx) {
    SettingsState *st = ctx->settings;
    SDL_Renderer *rend = ctx->render.renderer;
    const AppConfig *cfg = &ctx->config.cfg;

    const SettingsLayout *L = current_layout(ctx);
    if (!st->palette_valid || memcmp(&st->palette_theme, &cfg->theme, sizeof(Theme)) != 0) {
        settings_palette(&cfg->theme, &st->palette);
        st->palette_theme = cfg->theme;
        st->palette_valid = true;
    }
    const SettingsPalette *P = &st->palette;

    // Fonts: the page's own (opened by settings_prepare), or the main ones
    DrawEnv env;
    env.ctx = ctx; env.st = st; env.L = L; env.P = P;
    TTF_Font *const *fs = ctx->render.font_small;
    env.f_row        = ctx->render.font_list;
    env.f_title      = ctx->render.font_header;
    env.f_menu       = ctx->render.font_menu;
    env.f_row_small  = fs[FONT_SMALL_ROW]  ? fs[FONT_SMALL_ROW]  : ctx->render.font_footer;
    env.f_head_small = fs[FONT_SMALL_HEAD] ? fs[FONT_SMALL_HEAD] : ctx->render.font_footer;
    env.f_menu_small = fs[FONT_SMALL_MENU] ? fs[FONT_SMALL_MENU] : ctx->render.font_footer;

    SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(rend, P->page.r, P->page.g, P->page.b, 255);
    SDL_RenderClear(rend);

    char b1[FIT_OUT_LEN], b2[FIT_OUT_LEN], b3[FIT_OUT_LEN];

    // ── Title: "SETTINGS" in the accent colour, the version dim at the right ──
    {
        char ver[16];
        snprintf(ver, sizeof(ver), "v%s", VTREE_VERSION);
        int vw = fit_text(st, env.f_title, ver, L->w, false, b1);
        int title_max = L->w - 2 * L->margin - vw - L->gap;
        fit_text(st, env.f_title, tr("Settings_Header"), title_max, false, b2);
        text_in_band(env.f_title, b2, L->margin, 0, L->head_u, P->accent);
        text_in_band(env.f_title, b1, L->w - L->margin - vw, 0, L->head_u, P->dim);
    }

    // ── Tabs: shoulder badges at the ends, the three labels between ──────────
    {
        int lw[SETTINGS_TAB_COUNT];
        int l1w = fit_text(st, env.f_menu_small, btn_label(ctx, SDL_CONTROLLER_BUTTON_LEFTSHOULDER), L->w, false, b1);
        int r1w = fit_text(st, env.f_menu_small, btn_label(ctx, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER), L->w, false, b2);
        for (int t = 0; t < SETTINGS_TAB_COUNT; t++) lw[t] = fit_text(st, env.f_menu, tr(settings_tab_labels[t]), L->w, false, b3);
        SettingsTabsFit tf;
        settings_tabs_fit(L, l1w, r1w, lw, &tf);
        ui_stroke_round_rect(ctx, &tf.l1, L->tab_badge_r, L->rule_thick, P->dim);
        text_in_band(env.f_menu_small, b1, tf.l1.x + L->tab_badge_pad, tf.l1.y, tf.l1.h, P->dim);
        ui_stroke_round_rect(ctx, &tf.r1, L->tab_badge_r, L->rule_thick, P->dim);
        text_in_band(env.f_menu_small, b2, tf.r1.x + L->tab_badge_pad, tf.r1.y, tf.r1.h, P->dim);
        for (int t = 0; t < SETTINGS_TAB_COUNT; t++) {
            int w2 = fit_text(st, env.f_menu, tr(settings_tab_labels[t]), tf.label[t].w, false, b3);
            text_in_band(env.f_menu, b3, tf.label[t].x + (tf.label[t].w - w2) / 2, tf.label[t].y, tf.label[t].h,
                         t == st->tab ? P->text : P->dim);
            if (t == st->tab) fill_rect(rend, &tf.underline[t], P->accent);
        }
        SDL_Rect sep = { 0, L->sep_y, L->w, L->rule_thick };
        fill_rect(rend, &sep, P->rule);
    }

    // ── The list: headings and rows from the first visible item ──────────────
    int n;
    SettingDef *defs = tab_defs(st, &n);
    const SettingsItem *items = st->items[st->tab];
    const int nitems = st->nitems[st->tab];
    int sel_item = settings_item_of_row(items, nitems, st->index);
    if (sel_item < 0) sel_item = 0;
    const int top = settings_scroll(L, items, nitems, sel_item, st->top[st->tab]);
    st->top[st->tab] = top;
    const SDL_Rect list = L->list;
    SDL_RenderSetClipRect(rend, &list);
    {
        const SettingsGroup *groups = st->tab == 0 ? general_groups : st->tab == 1 ? display_groups : keys_groups;
        int end = settings_visible_end(L, items, nitems, top);
        // A list too short for even one whole row (the page does not fit) still draws
        // the selected row, partly visible, inside the clip, so it can be used
        if (end <= top && top < nitems) end = top + 1;
        int y = list.y;
        for (int i = top; i < end; i++) {
            if (items[i].heading) {
                const int fh = font_h(env.f_head_small);
                int hw = fit_text(st, env.f_head_small, tr(groups[items[i].index].key), L->value_r - L->text_x, false, b1);
                int ty = y + L->head_h - fh - (L->head_h - fh) / 3;
                draw_txt(env.f_head_small, b1, L->text_x, ty, P->dim);
                int rx = L->text_x + hw + L->gap;
                SDL_Rect rule = { rx, ty + fh / 2, L->fill_r - rx, L->rule_thick };
                fill_rect(rend, &rule, P->rule);
            } else {
                int r = items[i].index;
                if (r >= 0 && r < n) draw_row(&env, &defs[r], y, r == st->index);
            }
            y += settings_item_h(L, &items[i]);
        }
    }
    SDL_RenderSetClipRect(rend, NULL);

    // ── Scrollbar ─────────────────────────────────────────────────────────────
    {
        SDL_Rect track, thumb;
        if (settings_scrollbar(L, items, nitems, top, &track, &thumb)) {
            ui_fill_round_rect(ctx, &track, L->scroll_w / 2, P->sb_track);
            ui_fill_round_rect(ctx, &thumb, L->scroll_w / 2, P->sb_thumb);
        }
    }

    // ── Footer (the shared style, at the page's size) ────────────────────────
    // The band is always drawn (a faint empty one on the General and Display tabs).  On the Keys tab, [Y] Clear
    // while a key-binding row is selected (the fixed Y button of settings_handle_button; the Save and Close rows
    // ignore it).  While a button is awaited: the plain prompt, with no key shown, because any button is taken
    // as the binding (the Back button too: it is only refused, as already bound, when another row holds it)
    HintSpec hs = { "", NULL, { 0, false, false }, false };
    // Clear is offered only where the Y button would do something and the row is usable: not while the save prompt
    // is open, and not on a greyed row (keybind rows under --keyb, Menu2 outside two-menu mode)
    if (st->save_prompt) {
        // (the prompt has its own box; the footer stays empty)
    } else if (st->listening) {
        hs.markup = tr("Hint_Set_Bind");
        hs.prot.protect_all = true;                // one segment: cut at a narrow width rather than dropped
    } else if (clear_allowed(st, cfg, defs, n)) {
        hs.markup = tr("Hint_Set_Keys");
        hs.prot.protect_keys = HINT_PROT_SET_KEYS;
    }
    ui_draw_footer_hints(ctx, &hs, ui_len(ctx, 12), L->w, L->h, 0);

    // ── Save prompt: the flat modal ──────────────────────────────────────────
    if (st->save_prompt) {
        const char *prompt = tr("Settings_UnsavedPrompt");
        int pw_row = fit_text(st, env.f_menu, prompt, L->w * 4, false, b1);
        int pw_small = fit_text(st, env.f_menu_small, prompt, L->w * 4, false, b2);
        SettingsModal m;
        settings_modal_layout(L, pw_row, pw_small, &m);
        SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(rend, 0, 0, 0, 160);
        SDL_Rect scr = { 0, 0, L->w, L->h };
        SDL_RenderFillRect(rend, &scr);
        SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_NONE);
        SDL_Color mf = P->modal_fill;
        mf.a = 255;                                     // the box is opaque (the Bg of some themes equals MenuBg)
        fill_rect(rend, &m.box, mf);
        ui_draw_border(ctx, &m.box, L->rule_thick, P->modal_edge);
        fill_rect(rend, &m.stripe, P->modal_stripe);
        TTF_Font *pf = m.prompt_small ? env.f_menu_small : env.f_menu;
        fit_text(st, pf, prompt, m.prompt.w, false, b1);
        text_in_band(pf, b1, m.prompt.x, m.prompt.y, m.prompt.h, P->modal_text);
        const char *opts[2] = { tr("Settings_SaveAndClose"), tr("Settings_DiscardAndClose") };
        for (int i = 0; i < 2; i++) {
            const bool sel = i == st->save_prompt_sel;
            if (sel) {
                // Inside the box's edge (the last option ends on its bottom edge)
                const int et = L->rule_thick;
                SDL_Rect o = { m.option[i].x + et, m.option[i].y, m.option[i].w - 2 * et, m.option[i].h - (i == 1 ? et : 0) };
                fill_rect(rend, &o, P->modal_sel_fill);
                SDL_Rect bar = { o.x, o.y, L->bar_w, o.h };
                fill_rect(rend, &bar, P->modal_sel_accent);
            }
            fit_text(st, env.f_menu, opts[i], m.prompt.w, false, b2);
            text_in_band(env.f_menu, b2, m.prompt.x, m.option[i].y, m.option[i].h, sel ? P->modal_sel_text : P->modal_text);
        }
    }

    // ── Toast (Config saved / Already bound / ...) ───────────────────────────
    if (st->save_toast && SDL_GetTicks() < st->save_toast) {
        int tw = fit_text(st, env.f_menu, st->toast_msg, L->w * 4, false, b1);
        SettingsToast t;
        settings_toast_layout(L, tw, &t);
        fill_rect(rend, &t.box, P->toast_fill);
        ui_draw_border(ctx, &t.box, L->rule_thick, P->toast_edge);
        fill_rect(rend, &t.bar, P->toast_bar);
        fit_text(st, env.f_menu, st->toast_msg, t.text.w, false, b2);
        text_in_band(env.f_menu, b2, t.text.x, t.text.y, t.text.h, P->toast_text);
    }
}
