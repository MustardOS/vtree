// menu.c — context menu: top menu, system menu and file operations submenu
#include "menu.h"
#include "fileop.h"
#include "fonts.h"
#include "icons.h"
#include "lang.h"
#include "paste.h"
#include "render.h"
#include "ui_audio.h"
#include "ui_draw.h"
#include <stdlib.h>
#include <string.h>

// Top-level menu
#define TOPMENU_FILES    0
#define TOPMENU_SETTINGS 1
#define TOPMENU_DISKINFO 2
#define TOPMENU_ABOUT    3
#define TOPMENU_EXIT     4
#define TOPMENU_MAX      5
static const char *const topmenu_items[TOPMENU_MAX] = { "Menu_Files", "Menu_Settings", "Menu_DiskInfo", "Menu_About", "Menu_Exit" };

// The system menu: these top menu entries, in this order
static const int sys_items[] = { TOPMENU_SETTINGS, TOPMENU_ABOUT, TOPMENU_DISKINFO, TOPMENU_EXIT };
#define SYSMENU_COUNT ((int)(sizeof(sys_items) / sizeof(sys_items[0])))

// File-ops submenu
#define FILEMENU_COPY    0
#define FILEMENU_CUT     1
#define FILEMENU_PASTE   2
#define FILEMENU_SYMLINK 3
#define FILEMENU_RENAME  4
#define FILEMENU_DELETE  5
#define FILEMENU_NEWFILE 6
#define FILEMENU_NEWDIR  7
#define FILEMENU_BACK    8
#define FILEMENU_MAX     9
static const char *const filemenu_items[FILEMENU_MAX] = {
    "FileOp_Copy", "FileOp_Cut", "FileOp_Paste", "FileOp_Symlink",
    "FileOp_Rename", "FileOp_Delete", "FileOp_NewFile", "FileOp_NewFolder", "FileOp_Back"
};

struct MenuState {
    int  selection;        // row of the top or system menu
    int  file_selection;   // FILEMENU_*
    bool in_files;         // the file operations submenu is shown
    bool is_system;        // opened via k_menu2 (Settings/About/Disk Info/Exit only)
    bool delete_confirm;   // Delete has been pressed once
    // The widest label of any menu in the font in use, measured when the font
    // handles or the language change (not every frame)
    bool     widest_valid;
    unsigned widest_font_gen;
    int      widest_lang;
    int      widest_w;
};

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------
bool menu_init(AppContext *ctx) {
    ctx->menu = calloc(1, sizeof(*ctx->menu));
    return ctx->menu != NULL;
}

void menu_shutdown(AppContext *ctx) {
    free(ctx->menu);
    ctx->menu = NULL;
}

// ---------------------------------------------------------------------------
// Which file operations can be used.  Opening, the D-pad, hold-repeat and
// drawing each apply their own rules, which deliberately stay separate.
// ---------------------------------------------------------------------------
static bool symlink_unavailable(AppContext *ctx) {
    return ctx->clipboard.clip.op != OP_COPY || ctx->clipboard.clip.count == 0 ||
           (!fs_supports_symlinks(ctx->explorer.panes[0].current_path) &&
            !fs_supports_symlinks(ctx->explorer.panes[1].current_path));
}

// True if ".." is selected and nothing is marked in the panes shown: the
// single-file operations are then disabled.
static bool dotdot_only(AppContext *ctx) {
    const AppState *s = &ctx->explorer.panes[ctx->explorer.active_pane];
    bool any_marked = false;
    for (int i = 0; i < s->file_count; i++)
        if (s->files[i].marked) { any_marked = true; break; }
    if (!any_marked && !ctx->config.cfg.single_pane) {
        const AppState *o = &ctx->explorer.panes[1 - ctx->explorer.active_pane];
        for (int i = 0; i < o->file_count; i++)
            if (o->files[i].marked) { any_marked = true; break; }
    }
    return !any_marked && s->file_count > 0 &&
           strcmp(s->files[s->selected_index].name, "..") == 0;
}

static bool needs_entry(int item) {
    return item == FILEMENU_COPY   || item == FILEMENU_CUT ||
           item == FILEMENU_RENAME || item == FILEMENU_DELETE;
}

// The rule for opening the submenu and for D-pad presses.  BACK is hidden in
// two_menu_mode (Back is implicit via the menu key).
static bool file_item_skipped(AppContext *ctx, int item, bool dotdot) {
    return (dotdot && needs_entry(item)) ||
           (item == FILEMENU_PASTE   && ctx->clipboard.clip.op == OP_NONE) ||
           (item == FILEMENU_SYMLINK && symlink_unavailable(ctx)) ||
           (item == FILEMENU_BACK    && ctx->config.cfg.two_menu_mode);
}

// ---------------------------------------------------------------------------
// Opening and closing
// ---------------------------------------------------------------------------
// Show the file operations with the first usable item selected.
static void show_files(AppContext *ctx) {
    MenuState *m = ctx->menu;
    bool dotdot = dotdot_only(ctx);
    m->in_files       = true;
    m->file_selection = 0;
    while (file_item_skipped(ctx, m->file_selection, dotdot))
        m->file_selection++;
}

void menu_open(AppContext *ctx) {
    MenuState *m = ctx->menu;
    ctx->explorer.current_mode = MODE_CONTEXT_MENU;
    m->delete_confirm = false;
    m->is_system      = false;
    if (ctx->config.cfg.two_menu_mode) {
        show_files(ctx);
    } else {
        m->in_files  = false;
        m->selection = 0;
    }
}

void menu_open_system(AppContext *ctx) {
    MenuState *m = ctx->menu;
    ctx->explorer.current_mode = MODE_CONTEXT_MENU;
    m->in_files       = false;
    m->is_system      = true;
    m->selection      = 0;
    m->delete_confirm = false;
}

// Back out of the file operations: to the explorer in two_menu_mode, otherwise
// to the top menu.
static void close_files(AppContext *ctx) {
    MenuState *m = ctx->menu;
    if (ctx->config.cfg.two_menu_mode) ctx->explorer.current_mode = MODE_EXPLORER;
    else                               m->in_files = false;
    m->delete_confirm = false;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
static int wrap_step(int sel, int delta, int count) {
    return (sel + delta + count) % count;
}

// Move to the next usable file operation in direction delta.
static void files_move(AppContext *ctx, int delta) {
    MenuState *m = ctx->menu;
    bool dotdot = dotdot_only(ctx);
    do {
        m->file_selection = wrap_step(m->file_selection, delta, FILEMENU_MAX);
    } while (file_item_skipped(ctx, m->file_selection, dotdot));
    m->delete_confirm = false;
    ui_sound_navigate(ctx);
}

static MenuAction files_confirm(AppContext *ctx) {
    MenuState *m = ctx->menu;
    FileOp op = ctx->clipboard.clip.op;
    switch (m->file_selection) {
    case FILEMENU_BACK:    close_files(ctx); break;
    case FILEMENU_COPY:    return MENU_COPY;
    case FILEMENU_CUT:     return MENU_CUT;
    case FILEMENU_PASTE:   return op != OP_NONE ? MENU_PASTE : MENU_DONE;
    case FILEMENU_SYMLINK: return (op == OP_COPY && ctx->clipboard.clip.count > 0) ? MENU_SYMLINK : MENU_DONE;
    case FILEMENU_RENAME:  return MENU_RENAME;
    case FILEMENU_DELETE:
        if (!m->delete_confirm) { m->delete_confirm = true; break; }
        m->delete_confirm = false;
        return MENU_DELETE;
    case FILEMENU_NEWFILE: return MENU_NEW_FILE;
    case FILEMENU_NEWDIR:  return MENU_NEW_DIR;
    }
    return MENU_DONE;
}

static MenuAction files_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    if (btn == ctx->config.cfg.k_menu || btn == ctx->config.cfg.k_back) {
        close_files(ctx);
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        files_move(ctx, -1);
        return MENU_HOLD_UP;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        files_move(ctx, +1);
        return MENU_HOLD_DOWN;
    } else if (btn == ctx->config.cfg.k_confirm) {
        return files_confirm(ctx);
    }
    return MENU_DONE;
}

// The top menu and the system menu
static int top_count(const MenuState *m) {
    return m->is_system ? SYSMENU_COUNT : TOPMENU_MAX;
}

static MenuAction top_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    MenuState *m = ctx->menu;
    int count = top_count(m);
    if (btn == ctx->config.cfg.k_menu || btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu2) {
        ctx->explorer.current_mode = MODE_EXPLORER;
        m->is_system      = false;
        m->delete_confirm = false;
        paste_conflict_close(ctx);
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        m->selection = wrap_step(m->selection, -1, count);
        ui_sound_navigate(ctx);
        return MENU_HOLD_UP;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        m->selection = wrap_step(m->selection, +1, count);
        ui_sound_navigate(ctx);
        return MENU_HOLD_DOWN;
    } else if (btn == ctx->config.cfg.k_confirm) {
        switch (m->is_system ? sys_items[m->selection] : m->selection) {
        case TOPMENU_FILES:    show_files(ctx); break;
        case TOPMENU_SETTINGS: return MENU_SETTINGS;
        case TOPMENU_ABOUT:    return MENU_ABOUT;
        case TOPMENU_DISKINFO: return MENU_DISKINFO;
        case TOPMENU_EXIT:     return MENU_EXIT;
        }
    }
    return MENU_DONE;
}

MenuAction menu_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    return ctx->menu->in_files ? files_handle_button(ctx, btn) : top_handle_button(ctx, btn);
}

void menu_handle_repeat(AppContext *ctx, MenuStep step) {
    MenuState *m = ctx->menu;
    int delta = step == MENU_UP ? -1 : 1;
    if (m->in_files) {
        m->file_selection = wrap_step(m->file_selection, delta, FILEMENU_MAX);
        if (m->file_selection == FILEMENU_PASTE && ctx->clipboard.clip.op == OP_NONE)
            m->file_selection = wrap_step(m->file_selection, delta, FILEMENU_MAX);
        m->delete_confirm = false;
    } else {
        m->selection = wrap_step(m->selection, delta, top_count(m));
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
// The width of the widest label of every menu (top, system, file operations and the
// delete confirmation) in the menu font, from the cache in the menu state
static int widest_label(AppContext *ctx) {
    MenuState *m = ctx->menu;
    const unsigned gen = fonts_main_generation();
    const int lang = lang_current_index();
    if (m->widest_valid && m->widest_font_gen == gen && m->widest_lang == lang) return m->widest_w;
    int widest = 0;
    if (ctx->render.font_menu) {
        const char *labels[TOPMENU_MAX + FILEMENU_MAX + 1];
        int n = 0;
        for (int i = 0; i < TOPMENU_MAX; i++) labels[n++] = tr(topmenu_items[i]);
        for (int i = 0; i < FILEMENU_MAX; i++) labels[n++] = tr(filemenu_items[i]);
        labels[n++] = tr("FileOp_ConfirmDelete");
        for (int i = 0; i < n; i++) {
            int w = 0;
            if (TTF_SizeUTF8(ctx->render.font_menu, labels[i], &w, NULL) != 0) continue;
            // The Files entry also carries its chevron after its label (the chevron and a
            // gap), so it needs that much more room
            if (i == TOPMENU_FILES) w += ui_len(ctx, 10) + ui_len(ctx, 10);
            if (w > widest) widest = w;
        }
    }
    m->widest_valid = true; m->widest_font_gen = gen; m->widest_lang = lang; m->widest_w = widest;
    return widest;
}

void menu_draw(AppContext *ctx) {
    MenuState *m = ctx->menu;
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);

    // The rows of the menu shown, built below: at most the file operations (the longest list)
    FlatRow rows[FILEMENU_MAX > TOPMENU_MAX ? FILEMENU_MAX : TOPMENU_MAX];
    bool in_sub = m->in_files;
    int  filemenu_count = ctx->config.cfg.two_menu_mode ? FILEMENU_MAX - 1 : FILEMENU_MAX;
    int  item_count = in_sub ? filemenu_count : (m->is_system ? SYSMENU_COUNT : TOPMENU_MAX);
    int  sel_row = in_sub ? m->file_selection : m->selection;

    if (!in_sub) {
        // ── Top-level / system menu ────────────────────────────────
        SDL_Texture *top_icons[TOPMENU_MAX] = { icons_get(ICON_FOLDER), icons_get(ICON_SETTINGS),
            icons_get(ICON_DISKINFO), icons_get(ICON_ABOUT), icons_get(ICON_EXIT) };
        for (int i = 0; i < item_count; i++) {
            int ti = m->is_system ? sys_items[i] : i;  // actual TOPMENU_* index
            // The Files entry has a chevron (not shown in the system menu, which has no Files)
            rows[i] = (FlatRow){ top_icons[ti], tr(topmenu_items[ti]), false, false, false, ti == TOPMENU_FILES };
        }
    } else {
        // ── File ops submenu ────────────────────────────────────────
        SDL_Texture *sub_icons[FILEMENU_MAX] = {
            icons_get(ICON_COPY), icons_get(ICON_CUT), icons_get(ICON_PASTE),
            icons_get(ICON_SYMLINK), icons_get(ICON_RENAME), icons_get(ICON_DELETE),
            icons_get(ICON_NEWFILE), icons_get(ICON_NEWFOLDER), icons_get(ICON_DIRUP)
        };
        // Unlike input, drawing looks for marks in the active pane only.
        bool any_marked = false;
        const AppState *rs = &ctx->explorer.panes[ctx->explorer.active_pane];
        for (int ri = 0; ri < rs->file_count; ri++) if (rs->files[ri].marked) { any_marked = true; break; }
        bool dotdot = (!any_marked && rs->file_count > 0 &&
                       strcmp(rs->files[rs->selected_index].name, "..") == 0);
        int frow = 0;
        for (int i = 0; i < FILEMENU_MAX; i++) {
            if (i == FILEMENU_BACK && ctx->config.cfg.two_menu_mode) continue;
            bool dis = (i == FILEMENU_PASTE   && ctx->clipboard.clip.op == OP_NONE) ||
                       (i == FILEMENU_SYMLINK && symlink_unavailable(ctx)) ||
                       (dotdot && needs_entry(i));
            bool active = (i == FILEMENU_COPY && ctx->clipboard.clip.op == OP_COPY) || (i == FILEMENU_CUT && ctx->clipboard.clip.op == OP_CUT);
            const bool confirm = (i == FILEMENU_DELETE && m->delete_confirm);
            rows[frow++] = (FlatRow){ sub_icons[i], confirm ? tr("FileOp_ConfirmDelete") : tr(filemenu_items[i]),
                                      dis, active, confirm, false };
        }
        // (the Back row is last, so a hidden Back leaves every row's index as it was)
    }

    // The box is as wide as the widest label of any menu needs (icon, label and, for Files,
    // its chevron), at least len(270), and as tall as its rows: windowed if the screen is too short
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 270), .content_w = fm.icon + fm.icon_gap + widest_label(ctx),
                                 .has_icons = true, .rows = item_count, .sel = sel_row };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, NULL);
    ui_flat_list_rows(ctx, &mod, rows, item_count, sel_row);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}
