// dialogs.c — modal overlays: open-as chooser, message box, file info and about
#include "dialogs.h"
#include "explorer.h"
#include "fileop.h"
#include "icons.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_audio.h"
#include "ui_draw.h"
#include "version.h"
#include <dirent.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FILEINFO_MAX_LINES 8

// Chooser action IDs; they index act_labels and the icons in draw_chooser()
#define ACT_TEXT    0
#define ACT_HEX     1
#define ACT_IMG     2
#define ACT_INFO    3
#define ACT_CANCEL  4
#define ACT_EXEC    5
static const char *const act_labels[] = { "ActionChooser_Text", "ActionChooser_Hex", "ActionChooser_Image", "ActionChooser_Info", "ActionChooser_Cancel", "ActionChooser_Execute" };

struct DialogsState {
    // Open-as chooser
    int  choose_actions[8];   // action IDs for current menu
    int  choose_count;
    int  choose_selection;
    int  choose_default;      // index of the auto-selected "best" viewer
    char choose_path[MAX_PATH];
    bool choose_path_is_dir;
    int  choose_marked;       // marked-file count in the visible panes at open time
    // Message box
    bool message_active;
    bool message_drawn;       // it has been in a frame, so it can be dismissed
    char message_title[64];
    char message_text[DIALOGS_MESSAGE_MAX];
    // Editors' unsaved-changes prompt
    bool unsaved_active;
    int  unsaved_sel;         // row: 0 Save, 1 Discard, 2 Cancel
    // File info
    bool info_active;
    bool info_is_multi;
    bool info_is_dir;
    char info_lines[FILEINFO_MAX_LINES][256];
    int  info_line_count;
    // About box
    bool about_active;
    bool about_r1_held;       // combo state for about-screen easter egg
    bool about_dpad_up_held;
    bool about_combo_fired;
};

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------
bool dialogs_init(AppContext *ctx) {
    ctx->dialogs = calloc(1, sizeof(*ctx->dialogs));
    return ctx->dialogs != NULL;
}

void dialogs_shutdown(AppContext *ctx) {
    free(ctx->dialogs);
    ctx->dialogs = NULL;
}

// ---------------------------------------------------------------------------
// Message box
// ---------------------------------------------------------------------------
void dialogs_message_open(AppContext *ctx, const char *title, const char *text) {
    DialogsState *d = ctx->dialogs;
    snprintf(d->message_title, sizeof(d->message_title), "%s", title);
    snprintf(d->message_text, sizeof(d->message_text), "%s", text);
    text_fit_trim_partial(d->message_title);     // (a long text can be cut mid-character by the buffers)
    text_fit_trim_partial(d->message_text);
    d->message_active = true;
    d->message_drawn  = false;
}

// ---------------------------------------------------------------------------
// The Flat body modals (message, file info, About) and the chooser share these: widths are
// the natural widths of the texts through the fit cache, the box comes from flat_layout, and
// a line wider than the box is cut with an ellipsis (as the old code cut it, without one)
// ---------------------------------------------------------------------------
#define DIALOG_MIN_W 400          // the narrowest body modal, in reference pixels (len)

static int natural_w(AppContext *ctx, TTF_Font *f, const char *text) {
    char out[TEXT_FIT_OUT_LEN];
    return f ? ui_fit_text(ctx, f, text, UI_DIM_MAX, false, out) : 0;
}

static void draw_message(AppContext *ctx) {
    DialogsState *d = ctx->dialogs;
    d->message_drawn = true;
    const FlatPalette *P = ui_flat_palette(ctx);
    // (display copies: control bytes, from a file name in the text, show as '?')
    char title[TEXT_FIT_SRC_LEN], text[TEXT_FIT_SRC_LEN];
    text_fit_sanitise(d->message_title, title, sizeof(title));
    text_fit_sanitise(d->message_text, text, sizeof(text));

    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const int content = SDL_max(natural_w(ctx, ctx->render.font_header, title), natural_w(ctx, ctx->render.font_menu, text));
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, DIALOG_MIN_W), .content_w = content,
                                 .has_title = true, .has_hint = false, .body_lines = 1 };     // (any button closes it: no hint band)
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, NULL);
    ui_flat_modal_title(ctx, &mod, title, P->modal_warn, 0);       // an error: the warning colour
    ui_flat_body_line(ctx, &mod, 0, text, P->modal_text);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

void dialogs_failures_open(AppContext *ctx, int failed, int total) {
    char msg[DIALOGS_MESSAGE_MAX];
    snprintf(msg, sizeof(msg), tr("Error_OpFailed"), failed, total);
    dialogs_message_open(ctx, tr("Error_OpFailedTitle"), msg);
}

// ---------------------------------------------------------------------------
// Editors' unsaved-changes prompt
// ---------------------------------------------------------------------------
#define UNSAVED_CHOICES 3

void dialogs_unsaved_open(AppContext *ctx) {
    ctx->dialogs->unsaved_active = true;
    ctx->dialogs->unsaved_sel    = 0;
}

bool dialogs_unsaved_is_active(AppContext *ctx) {
    return ctx->dialogs->unsaved_active;
}

// The same controls as the settings page's save prompt
DialogsUnsavedAction dialogs_unsaved_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    DialogsState *d = ctx->dialogs;
    DialogsUnsavedAction act = DIALOGS_UNSAVED_WAIT;
    if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
        act = DIALOGS_UNSAVED_CANCEL;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP || btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
        if (d->unsaved_sel > 0) d->unsaved_sel--;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
        if (d->unsaved_sel < UNSAVED_CHOICES - 1) d->unsaved_sel++;
    } else if (btn == ctx->config.cfg.k_confirm) {
        act = d->unsaved_sel == 0 ? DIALOGS_UNSAVED_SAVE
            : d->unsaved_sel == 1 ? DIALOGS_UNSAVED_DISCARD
            :                       DIALOGS_UNSAVED_CANCEL;
    }
    if (act != DIALOGS_UNSAVED_WAIT) d->unsaved_active = false;
    return act;
}

void dialogs_editor_draw(AppContext *ctx) {
    const DialogsState *d = ctx->dialogs;
    if (d->unsaved_active) {
        const char *opts[UNSAVED_CHOICES] = {
            tr("Settings_SaveAndClose"), tr("Settings_DiscardAndClose"), tr("Paste_Cancel")
        };
        ui_draw_choice_modal(ctx, tr("Editor_UnsavedPrompt"), opts, UNSAVED_CHOICES, d->unsaved_sel);
    }
    if (d->message_active) draw_message(ctx);
}

// ---------------------------------------------------------------------------
// File info
// ---------------------------------------------------------------------------
static long long calc_dir_size(const char *path) {
    long long total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[MAX_PATH]; join_path(sub, path, e->d_name);
        struct stat st;
        if (lstat(sub, &st) == 0) {
            if (S_ISDIR(st.st_mode)) total += calc_dir_size(sub);
            else                     total += st.st_size;
        }
    }
    closedir(d);
    return total;
}

static void format_perms(mode_t m, char *out) {
    out[0] = S_ISLNK(m) ? 'l' : S_ISDIR(m) ? 'd' : '-';
    out[1] = (m & S_IRUSR) ? 'r' : '-'; out[2] = (m & S_IWUSR) ? 'w' : '-'; out[3] = (m & S_IXUSR) ? 'x' : '-';
    out[4] = (m & S_IRGRP) ? 'r' : '-'; out[5] = (m & S_IWGRP) ? 'w' : '-'; out[6] = (m & S_IXGRP) ? 'x' : '-';
    out[7] = (m & S_IROTH) ? 'r' : '-'; out[8] = (m & S_IWOTH) ? 'w' : '-'; out[9] = (m & S_IXOTH) ? 'x' : '-';
    out[10] = '\0';
}

static void info_open(AppContext *ctx, const char *path) {
    DialogsState *d = ctx->dialogs;
    d->info_line_count = 0;
    struct stat lst, st;
    if (lstat(path, &lst) != 0) {
        snprintf(d->info_lines[d->info_line_count++], 256, "%s", tr("FileInfo_CannotStat"));
        d->info_active = true;
        return;
    }
    bool is_link = S_ISLNK(lst.st_mode);
    struct stat *info = &lst;
    bool target_ok = false;
    if (is_link && stat(path, &st) == 0) { info = &st; target_ok = true; }

    // Name
    const char *base = strrchr(path, '/');
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Name"), base ? base + 1 : path);

    // Size — for directories walk recursively, otherwise use stat size
    char sz[32];
    bool item_is_dir = S_ISDIR(info->st_mode);
    long long item_size = item_is_dir ? calc_dir_size(path) : (long long)info->st_size;
    format_size(item_size, sz);
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Size"), sz, item_size);

    // Type
    const char *ftype = is_link ? (target_ok ? (S_ISDIR(info->st_mode) ? tr("FileInfo_TypeSymlinkDir") : tr("FileInfo_TypeSymlinkFile")) : tr("FileInfo_TypeSymlinkBroken")) :
                        S_ISDIR(lst.st_mode) ? tr("FileInfo_TypeDirectory") : tr("FileInfo_TypeRegular");
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Type"), ftype);

    // Permissions
    char perms[12];
    format_perms(lst.st_mode, perms);
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Perms"), perms, (unsigned)(lst.st_mode & 07777));

    // Owner / group
    char owner[64] = "", group[64] = "";
    struct passwd *pw = getpwuid(lst.st_uid);
    struct group  *gr = getgrgid(lst.st_gid);
    if (pw) snprintf(owner, sizeof(owner), "%s", pw->pw_name);
    else    snprintf(owner, sizeof(owner), "%u", lst.st_uid);
    if (gr) snprintf(group, sizeof(group), "%s", gr->gr_name);
    else    snprintf(group, sizeof(group), "%u", lst.st_gid);
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Owner"), owner, group);

    // Modified time
    char tbuf[64];
    struct tm *tm = localtime(&lst.st_mtime);
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d  %H:%M:%S", tm);
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Modified"), tbuf);

    // Symlink target
    if (is_link) {
        char target[MAX_PATH] = "";
        ssize_t n = readlink(path, target, MAX_PATH - 1);
        if (n > 0) { target[n] = '\0'; snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Target"), target); }
    }

    d->info_is_multi = false;
    d->info_is_dir   = item_is_dir;
    d->info_active   = true;
}

static void info_open_marked(AppContext *ctx) {
    DialogsState *d = ctx->dialogs;
    d->info_line_count = 0;

    int total = 0, nfiles = 0, ndirs = 0, nlinks = 0;
    long long total_size = 0;
    int first, end;
    explorer_visible_panes(ctx, &first, &end);
    for (int p = first; p < end; p++) {
        AppState *s = &ctx->explorer.panes[p];
        for (int i = 0; i < s->file_count; i++) {
            if (!s->files[i].marked) continue;
            total++;
            if      (s->files[i].is_dir)  ndirs++;
            else if (s->files[i].is_link) nlinks++;
            else                          nfiles++;
            char fp[MAX_PATH]; join_path(fp, s->current_path, s->files[i].name);
            total_size += s->files[i].is_dir ? calc_dir_size(fp) : s->files[i].size;
        }
    }

    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_ItemsSelected"),
             total, total == 1 ? "" : "s");

    if (ndirs > 0 && nfiles > 0)
        snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_FilesDirs"), nfiles, ndirs);
    else if (ndirs > 0)
        snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Dirs"), ndirs);
    else
        snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Files"), nfiles);

    if (nlinks > 0)
        snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_Symlinks"), nlinks);

    char sz[32];
    format_size(total_size, sz);
    snprintf(d->info_lines[d->info_line_count++], 256, tr("FileInfo_TotalSize"), sz);

    d->info_is_multi = true;
    d->info_is_dir   = (ndirs > 0 && nfiles == 0 && nlinks == 0);
    d->info_active   = true;
}

static void draw_info(AppContext *ctx) {
    const DialogsState *d = ctx->dialogs;
    const FlatPalette *P = ui_flat_palette(ctx);
    const char *fi_title = d->info_is_multi
        ? (d->info_is_dir ? tr("FileInfo_TitleDir") : tr("FileInfo_TitleSelection"))
        : (d->info_is_dir ? tr("FileInfo_TitleDir") : tr("FileInfo_TitleFile"));
    // The lines hold file names (and a link's target): show copies with control bytes as '?'
    char lines[FILEINFO_MAX_LINES][TEXT_FIT_SRC_LEN];
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    int content = 0;
    for (int i = 0; i < d->info_line_count; i++) {
        text_fit_sanitise(d->info_lines[i], lines[i], sizeof(lines[i]));
        content = SDL_max(content, natural_w(ctx, ctx->render.font_menu, lines[i]));
    }
    SDL_Texture *file_icon = icons_get(ICON_FILE);
    const int isz = ui_len(ctx, 24), indent = file_icon ? isz + ui_len(ctx, 6) : 0;
    content = SDL_max(content, indent + natural_w(ctx, ctx->render.font_header, fi_title));

    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, DIALOG_MIN_W), .content_w = content,
                                 .has_title = true, .has_hint = false, .body_lines = d->info_line_count };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, NULL);
    if (file_icon && mod.title.w >= indent && mod.title.h > 0) {
        const int s = SDL_min(isz, mod.title.h);
        SDL_Rect ir = { mod.title.x, mod.title.y + (mod.title.h - s) / 2, s, s };
        ui_draw_icon_tinted(ctx, file_icon, &ir, P->modal_dim, 255);
    }
    ui_flat_modal_title(ctx, &mod, fi_title, P->modal_text, mod.title.w >= indent ? indent : 0);
    for (int i = 0; i < d->info_line_count; i++) ui_flat_body_line(ctx, &mod, i, lines[i], P->modal_text);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

// ---------------------------------------------------------------------------
// Open-as chooser — actions depend on the file type
// ---------------------------------------------------------------------------
static bool is_shell_script(const char *name) {
    size_t n = strlen(name);
    return n >= 3 && strcmp(name + n - 3, ".sh") == 0;
}

void dialogs_chooser_open(AppContext *ctx, const char *path, const char *name) {
    DialogsState *d = ctx->dialogs;
    copy_str(d->choose_path, path, sizeof(d->choose_path));
    d->choose_count = 0;
    struct stat _st; bool is_dir = (stat(path, &_st) == 0 && S_ISDIR(_st.st_mode));
    d->choose_path_is_dir = is_dir;
    if (is_dir) {
        d->choose_default = 0;   // only Info offered; set default before pushing
    } else if (is_image_file(ctx, name)) {
        d->choose_actions[d->choose_count++] = ACT_IMG;
        d->choose_default  = 0;
    } else {
        bool text_known = is_text_file(ctx, name);
        d->choose_actions[d->choose_count++] = ACT_TEXT;
        d->choose_actions[d->choose_count++] = ACT_HEX;
        d->choose_default  = text_known ? 0 : 1;
        if (is_shell_script(name) && ctx->config.cfg.exec_scripts)
            d->choose_actions[d->choose_count++] = ACT_EXEC;
    }
    d->choose_actions[d->choose_count++] = ACT_INFO;
    d->choose_actions[d->choose_count++] = ACT_CANCEL;
    d->choose_selection = d->choose_default;
    d->info_active   = false;
    d->choose_marked = 0;
    int first, end;
    explorer_visible_panes(ctx, &first, &end);
    for (int _p = first; _p < end; _p++)
        for (int i = 0; i < ctx->explorer.panes[_p].file_count; i++)
            if (ctx->explorer.panes[_p].files[i].marked) d->choose_marked++;
    ctx->explorer.current_mode = MODE_VIEW_CHOOSE;
}

const char *dialogs_chooser_path(AppContext *ctx) {
    return ctx->dialogs->choose_path;
}

// "File info" in the chooser: marked entries take precedence over its path.
static void info_open_chosen(AppContext *ctx) {
    const DialogsState *d = ctx->dialogs;
    if (d->choose_marked == 1) {
        // single marked item — search the panes shown
        int first, end;
        explorer_visible_panes(ctx, &first, &end);
        for (int _p = first; _p < end; _p++) {
            AppState *cs = &ctx->explorer.panes[_p];
            bool found = false;
            for (int i = 0; i < cs->file_count; i++) {
                if (cs->files[i].marked) {
                    char fp[MAX_PATH];
                    join_path(fp, cs->current_path, cs->files[i].name);
                    info_open(ctx, fp); found = true; break;
                }
            }
            if (found) break;
        }
    } else if (d->choose_marked > 1) {
        info_open_marked(ctx);
    } else {
        info_open(ctx, d->choose_path);
    }
}

DialogsOpenAction dialogs_chooser_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    DialogsState *d = ctx->dialogs;
    if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
        ctx->explorer.current_mode = MODE_EXPLORER;
        ui_sound_back(ctx);
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        d->choose_selection = (d->choose_selection - 1 + d->choose_count) % d->choose_count;
        ui_sound_navigate(ctx);
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        d->choose_selection = (d->choose_selection + 1) % d->choose_count;
        ui_sound_navigate(ctx);
    } else if (btn == ctx->config.cfg.k_confirm) {
        ui_sound_confirm(ctx);
        int act = d->choose_actions[d->choose_selection];
        if      (act == ACT_CANCEL) { ctx->explorer.current_mode = MODE_EXPLORER; }
        else if (act == ACT_TEXT)   { return DIALOGS_OPEN_TEXT; }
        else if (act == ACT_HEX)    { return DIALOGS_OPEN_HEX; }
        else if (act == ACT_IMG)    { return DIALOGS_OPEN_IMAGE; }
        else if (act == ACT_INFO) {
            ctx->explorer.current_mode = MODE_EXPLORER;
            info_open_chosen(ctx);
        }
        else if (act == ACT_EXEC)   { return DIALOGS_OPEN_EXEC; }
    }
    return DIALOGS_OPEN_NONE;
}

static void draw_chooser(AppContext *ctx) {
    const DialogsState *d = ctx->dialogs;
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    SDL_Texture *act_icons[] = { icons_get(ICON_VIEWER), icons_get(ICON_HEXVIEW), icons_get(ICON_IMGVIEW),
                                 icons_get(ICON_FILEINFO), NULL, icons_get(ICON_EXEC) };

    // One row per action; the auto-selected viewer carries the "  *" marker as before
    FlatRow rows[8];
    char lbl[8][64];
    const int count = SDL_min(d->choose_count, 8);
    int content = natural_w(ctx, ctx->render.font_header, tr("ActionChooser_Title"));
    int widest = 0;
    for (int i = 0; i < count; i++) {
        const int act = d->choose_actions[i];
        const char *act_lbl = tr((d->choose_path_is_dir && act == ACT_INFO) ? "ActionChooser_DirInfo" : act_labels[act]);
        snprintf(lbl[i], sizeof(lbl[i]), i == d->choose_default ? "%s  *" : "%s", act_lbl);
        rows[i] = (FlatRow){ (act < 6) ? act_icons[act] : NULL, lbl[i], false, false, false, false };
        widest = SDL_max(widest, natural_w(ctx, ctx->render.font_menu, lbl[i]));
    }
    content = SDL_max(content, fm.icon + fm.icon_gap + widest);

    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 340), .content_w = content,
                                 .has_title = true, .has_hint = false, .has_icons = true,
                                 .rows = count, .sel = d->choose_selection };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, tr("ActionChooser_Title"));
    ui_flat_list_rows(ctx, &mod, rows, count, d->choose_selection);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

// ---------------------------------------------------------------------------
// About box
// ---------------------------------------------------------------------------
void dialogs_about_open(AppContext *ctx) {
    ctx->dialogs->about_active = true;
}

void dialogs_about_hide(AppContext *ctx) {
    ctx->dialogs->about_active = false;
}

bool dialogs_about_is_active(AppContext *ctx) {
    return ctx->dialogs->about_active;
}

bool dialogs_about_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    DialogsState *d = ctx->dialogs;
    if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
        d->about_r1_held = true;   // silent — wait for combo or release
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP && d->about_r1_held) {
        d->about_dpad_up_held = true;  // still silent
    } else if (btn == SDL_CONTROLLER_BUTTON_A && d->about_r1_held && d->about_dpad_up_held) {
        // Combo: R1 + DpadUp + A → snake
        d->about_combo_fired = true;
        d->about_active = false;
        d->about_r1_held = d->about_dpad_up_held = false;
        return true;
    } else {
        d->about_active = false;  // any other button dismisses
        d->about_r1_held = d->about_dpad_up_held = d->about_combo_fired = false;
    }
    return false;
}

void dialogs_about_handle_release(AppContext *ctx, SDL_GameControllerButton btn) {
    DialogsState *d = ctx->dialogs;
    // R1 release on about screen: dismiss if combo wasn't triggered
    if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER && d->about_active) {
        if (!d->about_combo_fired) d->about_active = false;
        d->about_r1_held = d->about_dpad_up_held = d->about_combo_fired = false;
    }
}

void dialogs_about_draw(AppContext *ctx) {
    const FlatPalette *P = ui_flat_palette(ctx);
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const int logo_sz = ui_len(ctx, 64), len4 = ui_len(ctx, 4);
    const char *lines[4] = { tr("About_Subtitle"), tr("About_BuiltWith"), tr("About_Font"), tr("About_Icons") };

    // The title band holds the logo and, beside it, the name and version; the row is centred
    SDL_Texture *logo = icons_get(ICON_LOGO);
    const int tw1 = natural_w(ctx, ctx->render.font_header, tr("AppTitle"));
    const int tw2 = natural_w(ctx, ctx->render.font_footer, "v" VTREE_VERSION);
    const int text_col_w = SDL_max(tw1, tw2);
    const int logo_w = logo ? logo_sz + ui_len(ctx, 12) : 0;
    const int row_w = logo_w + text_col_w;
    int content = row_w;
    for (int i = 0; i < 4; i++) content = SDL_max(content, natural_w(ctx, ctx->render.font_menu, lines[i]));

    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, DIALOG_MIN_W), .content_w = content,
                                 .has_title = true, .has_hint = false, .body_lines = 4,
                                 .title_h = logo_sz + ui_len(ctx, 20) };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, NULL);

    if (mod.title.h > 0) {
        const int sz = SDL_min(logo_sz, mod.title.h);
        const int row_x = SDL_max(mod.box.x, mod.box.x + (mod.box.w - row_w) / 2);
        const int row_y = mod.title.y + (mod.title.h - sz) / 2;
        if (logo) {
            SDL_Rect lr = { row_x, row_y, sz, sz };
            SDL_RenderCopy(ctx->render.renderer, logo, NULL, &lr);     // the logo is drawn as it is, untinted
        }
        const int txt_x = row_x + logo_w;
        const int avail = SDL_max(0, mod.box.x + mod.box.w - txt_x - fm.pad_x);
        const int hfh = ctx->render.font_header ? TTF_FontHeight(ctx->render.font_header) : ctx->render.ui.font_px[UI_FONT_HEADER];
        const int ffh = ctx->render.font_footer ? TTF_FontHeight(ctx->render.font_footer) : ctx->render.ui.font_px[UI_FONT_FOOTER];
        const int txt_y = row_y + (sz - (hfh + len4 + ffh)) / 2;
        char buf[TEXT_FIT_OUT_LEN];
        if (ctx->render.font_header) {
            ui_fit_text(ctx, ctx->render.font_header, tr("AppTitle"), avail, false, buf);
            draw_txt(ctx->render.font_header, buf, txt_x, txt_y, P->modal_text);
        }
        if (ctx->render.font_footer) {
            ui_fit_text(ctx, ctx->render.font_footer, "v" VTREE_VERSION, avail, false, buf);
            draw_txt(ctx->render.font_footer, buf, txt_x, txt_y + hfh + len4, P->modal_stripe);
        }
    }
    ui_flat_body_line(ctx, &mod, 0, lines[0], P->modal_text);
    for (int i = 1; i < 4; i++) ui_flat_body_line(ctx, &mod, i, lines[i], P->modal_dim);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

// ---------------------------------------------------------------------------
// Input and drawing
// ---------------------------------------------------------------------------
bool dialogs_message_is_active(AppContext *ctx) {
    return ctx->dialogs->message_active;
}

bool dialogs_dismiss(AppContext *ctx) {
    DialogsState *d = ctx->dialogs;
    if (d->message_active) {
        // Presses queued while a long operation ran must not remove a box
        // nobody has seen: they are used up and it stays
        if (d->message_drawn) d->message_active = false;
        return true;
    }
    if (d->info_active)    { d->info_active    = false; return true; }
    return false;
}

void dialogs_draw(AppContext *ctx) {
    const DialogsState *d = ctx->dialogs;
    if (ctx->explorer.current_mode == MODE_VIEW_CHOOSE) draw_chooser(ctx);
    if (ctx->explorer.current_mode != MODE_EXPLORER) return;
    if (d->message_active) draw_message(ctx);
    if (d->info_active)    draw_info(ctx);
}
