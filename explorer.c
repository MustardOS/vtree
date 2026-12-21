// explorer.c — dual-pane file explorer: drawing, navigation and marking
#include "explorer.h"
#include "fileactions.h"
#include "fileop.h"
#include "icons.h"
#include "lang.h"
#include "render.h"
#include "ui_audio.h"
#include "explorer_layout.h"
#include "ui_draw.h"
#include "ui_shapes.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>

static int clipboard_badge_side(AppContext *ctx, int *tw_out, int *th_out);

/* The toast is drawn and set only here.  File-scope rather than in AppContext:
 * no other module reads it and it owns no resources. */
static Uint32 explorer_toast_until = 0;      // non-zero until toast expires
static char   explorer_toast_msg[64] = "";

void explorer_visible_panes(const AppContext *ctx, int *first, int *end) {
    bool single = ctx->config.cfg.single_pane;
    *first = single ? ctx->explorer.active_pane : 0;
    *end   = single ? ctx->explorer.active_pane + 1 : 2;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
// The metrics and layout the explorer is drawn with, for the view actually rendered
// (render.view_w/h).  Drawing and paging both use this one, so they cannot disagree
// about how many rows a page is.
static void explorer_current_layout(const AppContext *ctx, ExpMetrics *m, ExpLayout *L) {
    exp_metrics(&ctx->render.ui, ctx->render.font_list ? TTF_FontHeight(ctx->render.font_list) : 0,
                ui_header_bar_h(ctx), ui_footer_bar_h(ctx), m);
    exp_layout_compute(ctx->render.view_w, ctx->render.view_h, ctx->config.cfg.single_pane, m, L);
}

// ---------------------------------------------------------------------------
// Toast
// ---------------------------------------------------------------------------
void explorer_show_toast(const char *msg) {
    // (the text is measured when drawn, through the fit cache)
    copy_str(explorer_toast_msg, msg, sizeof(explorer_toast_msg));
    explorer_toast_until = SDL_GetTicks() + 1600;
}

void explorer_draw_toast(AppContext *ctx) {
    if (!explorer_toast_until || SDL_GetTicks() >= explorer_toast_until) return;

    // With the clipboard badge on screen the toast keeps clear of it: it is centred, so
    // it gives up the badge's width (and its margins) on both sides
    const int keep_clear = (ctx->clipboard.clip.op != OP_NONE) ? clipboard_badge_side(ctx, NULL, NULL) + 2 * ui_len(ctx, 8) : 0;
    ui_flat_toast(ctx, explorer_toast_msg, keep_clear);
}

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------
static void select_previous(AppState *s) {
    if (s->selected_index > 0) s->selected_index--;
    else if (s->file_count > 0) s->selected_index = s->file_count - 1;
}

static void select_next(AppState *s) {
    if (s->selected_index < s->file_count - 1) s->selected_index++;
    else s->selected_index = 0;
}

// Whole rows that fit between header and footer, at least one.
static int page_rows(const AppContext *ctx) {
    ExpMetrics m;
    ExpLayout L;
    explorer_current_layout(ctx, &m, &L);
    return L.page_rows;
}

static void page_up(const AppContext *ctx, AppState *s) {
    int page    = page_rows(ctx);
    int new_top = SDL_max(0, s->scroll_offset - page);
    s->scroll_offset  = new_top;
    s->selected_index = new_top;
}

static void page_down(const AppContext *ctx, AppState *s) {
    if (s->file_count == 0) return;   // would leave selected_index at -1
    int page    = page_rows(ctx);
    int new_top = SDL_min(SDL_max(0, s->file_count - page), s->scroll_offset + page);
    s->scroll_offset  = new_top;
    s->selected_index = SDL_min(s->file_count - 1, new_top + page - 1);
}

static void select_entry_by_name(AppState *s, const char *name) {
    for (int i = 0; i < s->file_count; i++) {
        if (strcmp(s->files[i].name, name) == 0) {
            s->selected_index = i;
            return;
        }
    }
}

static bool can_open(const char *path) {
    DIR *d = opendir(path);
    if (!d) return false;
    closedir(d);
    return true;
}

// Load the parent directory into the active pane and select the folder left.
// If the parent cannot be loaded the pane stays as it is, unless the folder
// shown can no longer be opened either (deleted, or its card removed): then
// carry on upwards, so the pane is not stuck there.
static void go_to_parent(AppContext *ctx, AppState *s) {
    char next[MAX_PATH];
    char entered_dir[256] = "";
    copy_str(next, s->current_path, sizeof(next));
    for (;;) {
        char *last = strrchr(next, '/');
        if (!last) return;            // no folder was ever loaded
        copy_str(entered_dir, last + 1, sizeof(entered_dir));
        if (last == next) next[1] = '\0';
        else              *last = '\0';
        if (load_dir(ctx, ctx->explorer.active_pane, next)) break;
        if (strcmp(next, "/") == 0 || can_open(s->current_path)) return;
    }
    if (entered_dir[0]) select_entry_by_name(s, entered_dir);
}

static ExplorerResult confirm_selection(AppContext *ctx, AppState *s) {
    if (s->file_count == 0) return EXPLORER_DONE;
    ui_sound_confirm(ctx);
    FileEntry *fe = &s->files[s->selected_index];
    int num_marked = 0;
    for (int i = 0; i < s->file_count; i++)
        if (s->files[i].marked) num_marked++;
    // multi-select active: show info chooser instead of entering dir
    if (!fe->is_dir || (strcmp(fe->name, "..") != 0 && num_marked > 0))
        return EXPLORER_OPEN;
    if (strcmp(fe->name, "..") == 0) {
        go_to_parent(ctx, s);
    } else {
        char next[MAX_PATH];
        join_path(next, s->current_path, fe->name);
        load_dir(ctx, ctx->explorer.active_pane, next);
    }
    return EXPLORER_DONE;
}

// Clear the marks if there are any, otherwise go to the parent directory.
static void back_out(AppContext *ctx, AppState *s) {
    ui_sound_back(ctx);
    // if any files are marked, first B press clears marks only
    bool any_marked = false;
    for (int i = 0; i < s->file_count; i++)
        if (s->files[i].marked) { any_marked = true; break; }
    if (any_marked) {
        int cleared_count = 0;
        for (int i = 0; i < s->file_count; i++)
            if (s->files[i].marked) { s->files[i].marked = false; cleared_count++; }
        char msg[sizeof(explorer_toast_msg)];
        snprintf(msg, sizeof(msg), tr("Marks_Cleared"), cleared_count);
        explorer_show_toast(msg);
    } else {
        go_to_parent(ctx, s);
    }
}

ExplorerResult explorer_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    AppState *s = &ctx->explorer.panes[ctx->explorer.active_pane];

    /* The order of these tests matters: the configurable buttons may be bound
     * to the same button as each other or as the D-pad. */
    if (btn == ctx->config.cfg.k_mark) {
        if (s->file_count > 0 && strcmp(s->files[s->selected_index].name, "..") != 0) {
            s->files[s->selected_index].marked = !s->files[s->selected_index].marked;
            ui_sound_mark(ctx);
            // advance one row after marking to allow rapid multi-select
            if (s->selected_index < s->file_count - 1) s->selected_index++;
        }
    } else if (btn == ctx->config.cfg.k_pgup) {
        page_up(ctx, s);
        return EXPLORER_HOLD_PAGE_UP;
    } else if (btn == ctx->config.cfg.k_pgdn) {
        page_down(ctx, s);
        return EXPLORER_HOLD_PAGE_DOWN;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        select_previous(s);
        ui_sound_navigate(ctx);
        return EXPLORER_HOLD_UP;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        select_next(s);
        ui_sound_navigate(ctx);
        return EXPLORER_HOLD_DOWN;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT && !ctx->config.cfg.single_pane) {
        if (ctx->explorer.active_pane != 0) ui_sound_navigate(ctx);
        ctx->explorer.active_pane = 0;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT && !ctx->config.cfg.single_pane) {
        if (ctx->explorer.active_pane != 1) ui_sound_navigate(ctx);
        ctx->explorer.active_pane = 1;
    } else if (btn == ctx->config.cfg.k_confirm) {
        return confirm_selection(ctx, s);
    } else if (btn == ctx->config.cfg.k_back) {
        back_out(ctx, s);
    }
    return EXPLORER_DONE;
}

void explorer_handle_repeat(AppContext *ctx, ExplorerStep step) {
    AppState *s = &ctx->explorer.panes[ctx->explorer.active_pane];
    switch (step) {
    case EXPLORER_UP:        select_previous(s); break;
    case EXPLORER_DOWN:      select_next(s);     break;
    case EXPLORER_LEFT:      if (!ctx->config.cfg.single_pane) ctx->explorer.active_pane = 0; break;
    case EXPLORER_RIGHT:     if (!ctx->config.cfg.single_pane) ctx->explorer.active_pane = 1; break;
    case EXPLORER_PAGE_UP:   page_up(ctx, s);    break;
    case EXPLORER_PAGE_DOWN: page_down(ctx, s);  break;
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

// True if panes[pane_idx].files[file_idx] is currently in the clipboard
static bool file_in_clipboard(const AppContext *ctx, int pane_idx, int file_idx) {
    const AppState *s = &ctx->explorer.panes[pane_idx];
    char full[MAX_PATH];
    join_path(full, s->current_path, s->files[file_idx].name);
    return fileactions_clipboard_contains(ctx, full);   // every frame, every row
}

// A fill of one colour
static void fill(SDL_Renderer *r, const SDL_Rect *rc, SDL_Color c) {
    if (rc->w <= 0 || rc->h <= 0) return;
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
    SDL_RenderFillRect(r, rc);
}

// The part of a path after its last '/' (the whole of "/" itself) and, in dir, the
// part before it without the slash.  Only the last 255 bytes of a long path are looked
// at (what the text-fit cache keeps), from a character start.
static const char *path_split(const char *path, char *dir, size_t dir_size) {
    size_t n = strlen(path);
    const char *base = path;
    if (n > TEXT_FIT_SRC_LEN - 1) {
        base = path + (n - (TEXT_FIT_SRC_LEN - 1));
        while (*base && ((unsigned char)*base & 0xC0) == 0x80) base++;
        path = base;
    }
    const char *slash = strrchr(path, '/');
    dir[0] = '\0';
    if (!slash || slash[1] == '\0') return path[0] ? path : "/";     // "/" or a name with no slash
    if (slash == path) { copy_str(dir, "/", dir_size); return slash + 1; }
    size_t dn = (size_t)(slash - path);
    if (dn >= dir_size) dn = dir_size - 1;
    memcpy(dir, path, dn);
    dir[dn] = '\0';
    return slash + 1;
}

// One pane: its title band and its rows (the Flat look: no fills but the selected row,
// no zebra stripes), then the scrollbar lane.
static void draw_pane(AppContext *ctx, const ExpLayout *L, const ExpMetrics *m, const FlatPalette *P, int slot, int p) {
    SDL_Renderer *rend = ctx->render.renderer;
    const ExpPane *pn = &L->pane[slot];
    AppState *s = &ctx->explorer.panes[p];
    const bool active = (p == ctx->explorer.active_pane);
    const int item_h = L->item_h;
    const int rule = SDL_max(1, m->rule);
    char b1[TEXT_FIT_OUT_LEN], b2[TEXT_FIT_OUT_LEN];

    SDL_RenderSetClipRect(rend, &pn->area);

    // ── Title band: the folder's name (accent while the pane is active), the parent path dim ──
    {
        char dir_raw[MAX_PATH], dir[TEXT_FIT_SRC_LEN];
        const char *title_raw = path_split(s->current_path, dir_raw, sizeof(dir_raw));
        // (display copies: control bytes show as '?'; path_split already kept the last 255 bytes of
        // a long path at a character start, which is what keep_end wants, and the tail copy keeps the end)
        char title[TEXT_FIT_SRC_LEN];
        text_fit_sanitise(title_raw, title, sizeof(title));
        text_fit_sanitise_tail(dir_raw, dir, sizeof(dir));
        const int huge = EXP_DIM_MAX;
        const int title_nat = ui_fit_text(ctx, ctx->render.font_header, title, huge, false, b1);
        const int path_nat  = dir[0] ? ui_fit_text(ctx, ctx->render.font_header, dir, huge, true, b2) : 0;
        ExpHeader H;
        exp_header_layout(pn, title_nat, path_nat, m, &H);
        const int ty = ui_text_y_role(ctx, UI_FONT_HEADER, 0, pn->head.h);
        ui_fit_text(ctx, ctx->render.font_header, title, H.title_w, false, b1);
        draw_txt(ctx->render.font_header, b1, H.title_x, ty, active ? P->accent : P->text);
        if (H.path_x >= 0) {
            ui_fit_text(ctx, ctx->render.font_header, dir, H.path_w, true, b2);
            draw_txt(ctx->render.font_header, b2, H.path_x, ty, P->dim);
        }
        SDL_Rect hair = { pn->head.x, pn->head.h - rule, pn->head.w, rule };
        fill(rend, &hair, P->rule);
        if (active) fill(rend, &H.underline, P->accent);     // the active pane: accent title and its underline
    }

    // ── Rows ──
    SDL_RenderSetClipRect(rend, &pn->list);
    // (the scroll offset follows the rule it always did, with the whole rows as the page)
    s->scroll_offset = exp_scroll_top(s->selected_index, L->whole_rows, s->scroll_offset);
    const int rows = exp_rows_to_draw(L);
    for (int r = 0; r < rows && s->scroll_offset + r < s->file_count; r++) {
        const int i = s->scroll_offset + r;
        const FileEntry *fe = &s->files[i];
        const bool selected = active && i == s->selected_index;
        const bool in_clip = (ctx->clipboard.clip.op != OP_NONE) && file_in_clipboard(ctx, p, i);
        const bool is_cut  = in_clip && (ctx->clipboard.clip.op == OP_CUT);
        const unsigned flags = (is_cut ? EXP_ROW_CUT : 0u) | (in_clip && !is_cut ? EXP_ROW_COPIED : 0u) |
                               (fe->marked ? EXP_ROW_MARKED : 0u) | (selected ? EXP_ROW_SELECTED : 0u) |
                               (fe->is_link ? EXP_ROW_LINK : 0u);
        const SDL_Color col = exp_look_colour(P, exp_row_look(flags), selected);
        ExpRow part;
        exp_row_parts(L, m, slot, r, fe->marked, &part);
        if (selected) {
            fill(rend, &part.row, P->sel_fill);
            fill(rend, &part.bar, P->sel_accent);
        }
        SDL_Texture *icn = get_file_icon(ctx, fe);
        if (icn) {
            SDL_SetTextureAlphaMod(icn, is_cut ? 100 : 255);
            if (ctx->config.cfg.tint_icons) SDL_SetTextureColorMod(icn, col.r, col.g, col.b);
            SDL_RenderCopy(rend, icn, NULL, &part.icon);
            SDL_SetTextureAlphaMod(icn, 255);
            SDL_SetTextureColorMod(icn, 255, 255, 255);
        }
        // (a copy for display: control bytes in a name show as '?'; fe->name itself is untouched)
        char shown[TEXT_FIT_SRC_LEN];
        text_fit_sanitise(fe->name, shown, sizeof(shown));
        ui_fit_text(ctx, ctx->render.font_list, shown, part.text.w, false, b1);
        draw_txt(ctx->render.font_list, b1, part.text.x, ui_text_y_role(ctx, UI_FONT_LIST, part.row.y, item_h), col);
        if (fe->marked) {                                          // a drawn check mark at the row's right end
            SDL_Rect spans[UI_CHECK_MAX];
            int n = ui_check_spans(&part.check, SDL_max(2, ui_len(ctx, 2)), spans, UI_CHECK_MAX);
            if (n > 0) {
                const SDL_Color cc = exp_look_colour(P, EXP_LOOK_MARKED, selected);
                SDL_SetRenderDrawColor(rend, cc.r, cc.g, cc.b, 255);
                SDL_RenderFillRects(rend, spans, n);
            }
        }
    }

    // ── Empty folder ──
    // (a folder with only its ".." row counts as empty too)
    if (s->file_count == 0 || (s->file_count == 1 && strcmp(s->files[0].name, "..") == 0)) {
        const char *msg = tr("Explorer_EmptyFolder");
        const int w = ui_fit_text(ctx, ctx->render.font_list, msg, pn->list.w - 2 * m->inset, false, b1);
        draw_txt(ctx->render.font_list, b1, pn->list.x + (pn->list.w - w) / 2,
                 ui_text_y_role(ctx, UI_FONT_LIST, pn->list.y + item_h, item_h), P->dim);
    }

    // ── Scrollbar lane ──
    SDL_Rect thumb;
    if (exp_scrollbar(&pn->track, s->file_count, L->page_rows, s->scroll_offset, m->thumb_min, &thumb)) {
        ui_fill_round_rect(ctx, &pn->track, pn->track.w / 2, P->sb_track);
        ui_fill_round_rect(ctx, &thumb, thumb.w / 2, P->sb_thumb);
    }
    SDL_RenderSetClipRect(rend, NULL);
}

// The footer: a faint band with the selected entry's name on the left and, at the right,
// its size, its place in the folder ("3 / 11") and the marked count with a check mark.
static void draw_footer(AppContext *ctx, const ExpLayout *L, const ExpMetrics *m, const FlatPalette *P) {
    SDL_Renderer *rend = ctx->render.renderer;
    // (a footer font that failed to open falls back to a main one; the check mark is a shape)
    TTF_Font *f = ctx->render.font_footer ? ctx->render.font_footer
                : ctx->render.font_list   ? ctx->render.font_list : ctx->render.font_menu;
    const AppState *fps = &ctx->explorer.panes[ctx->explorer.active_pane];
    char name_nat[TEXT_FIT_OUT_LEN], b1[TEXT_FIT_OUT_LEN];
    char size_txt[32] = "", index_txt[40] = "", mark_txt[16] = "";
    char name_buf[TEXT_FIT_SRC_LEN] = "";      // the selected name for display (control bytes as '?')
    const char *name = name_buf;

    fill(rend, &L->foot, P->bar_fill);
    SDL_Rect hair = { 0, L->foot.y, L->foot.w, SDL_max(1, m->rule) };
    fill(rend, &hair, P->bar_rule);

    if (fps->file_count > 0) {
        const FileEntry *sel = &fps->files[fps->selected_index];
        text_fit_sanitise(sel->name, name_buf, sizeof(name_buf));
        if (sel->is_dir) copy_str(size_txt, tr("Footer_SizeDir"), sizeof(size_txt));
        else             format_size(sel->size, size_txt);
        const int has_dd = (strcmp(fps->files[0].name, "..") == 0) ? 1 : 0;
        const int total  = fps->file_count - has_dd;
        const int index  = (fps->selected_index >= has_dd) ? fps->selected_index - has_dd + 1 : 0;
        if (index > 0) snprintf(index_txt, sizeof(index_txt), "%d / %d", index, total);   // from integers, no translation
    }
    int total_marked = 0, first, end;
    explorer_visible_panes(ctx, &first, &end);
    for (int p = first; p < end; p++)
        for (int i = 0; i < ctx->explorer.panes[p].file_count; i++)
            if (ctx->explorer.panes[p].files[i].marked) total_marked++;
    if (total_marked > 0) snprintf(mark_txt, sizeof(mark_txt), "%d", total_marked);

    const int huge = EXP_DIM_MAX;
    const int name_w  = name[0] ? ui_fit_text(ctx, f, name, huge, false, name_nat) : 0;
    const int size_w  = size_txt[0] ? ui_fit_text(ctx, f, size_txt, huge, false, b1) : 0;
    const int index_w = index_txt[0] ? ui_fit_text(ctx, f, index_txt, huge, false, b1) : 0;
    const int count_w = mark_txt[0] ? ui_fit_text(ctx, f, mark_txt, huge, false, b1) : 0;
    // The marked item's width includes its check mark (as large as the layout will draw it: not
    // above the band's height), so it is never 0 (and is never dropped)
    const int marked_w = SDL_clamp(m->foot_check_sz, 0, L->foot.h) + m->foot_check_gap + count_w;

    ExpFooter F;
    exp_footer_layout(L, name_w, size_w, index_w, total_marked > 0, marked_w, m, &F);
    const int ty = ui_text_y_role(ctx, UI_FONT_FOOTER, L->foot.y, L->foot.h);
    if (name[0] && F.name_w > 0) {
        ui_fit_text(ctx, f, name, F.name_w, false, b1);
        draw_txt(f, b1, F.name_x, ty, P->text);
    }
    if (F.show_size)  { ui_fit_text(ctx, f, size_txt, size_w, false, b1);   draw_txt(f, b1, F.size_x, ty, P->bar_text); }
    if (F.show_index) { ui_fit_text(ctx, f, index_txt, index_w, false, b1); draw_txt(f, b1, F.index_x, ty, P->bar_text); }
    if (F.show_marked) {
        SDL_Rect spans[UI_CHECK_MAX];
        int n = ui_check_spans(&F.check, SDL_max(2, ui_len(ctx, 2)), spans, UI_CHECK_MAX);
        if (n > 0) {
            SDL_SetRenderDrawColor(rend, P->bar_marked.r, P->bar_marked.g, P->bar_marked.b, 255);
            SDL_RenderFillRects(rend, spans, n);
        }
        if (mark_txt[0]) {
            ui_fit_text(ctx, f, mark_txt, count_w, false, b1);
            draw_txt(f, b1, F.count_x, ty, P->bar_marked);
        }
    }
}

// The side of the clipboard badge: the count text, measured through the fit cache (not every
// frame), sits bottom-right beside the icon, so the badge is wide enough for icon + text +
// three paddings and high enough for the text and two paddings, however large the footer
// font is.  At the reference size and a one-digit count this is the 52 px square it always was.
static int clipboard_badge_side(AppContext *ctx, int *tw_out, int *th_out) {
    TTF_Font *f = ctx->render.font_footer ? ctx->render.font_footer : ctx->render.font_list;
    char cnt[12], fit[TEXT_FIT_OUT_LEN];   // any int
    snprintf(cnt, sizeof(cnt), "%d", ctx->clipboard.clip.count);
    const int tw = f ? ui_fit_text(ctx, f, cnt, UI_DIM_MAX, false, fit) : 0;
    const int th = f ? TTF_FontHeight(f) : 0;
    if (tw_out) *tw_out = tw;
    if (th_out) *th_out = th;
    return SDL_max(ui_len(ctx, 52), SDL_max(ui_len(ctx, 26) + tw + 3 * ui_len(ctx, 5), th + ui_len(ctx, 3) + 2 * ui_len(ctx, 5)));
}

// Clipboard badge — icon + count, floating above bottom-right corner
static void draw_clipboard_badge(AppContext *ctx) {
    if (ctx->clipboard.clip.op == OP_NONE) return;

    SDL_Renderer *rend = ctx->render.renderer;
    const FlatPalette *P = ui_flat_palette(ctx);
    TTF_Font *f = ctx->render.font_footer ? ctx->render.font_footer : ctx->render.font_list;
    SDL_Texture *clip_icon = icons_get((ctx->clipboard.clip.op == OP_CUT) ? ICON_CUT : ICON_COPY);
    const int ico    = ui_len(ctx, 26);   // icon size within badge
    const int pad    = ui_len(ctx, 5);    // inner padding from the edge
    const int margin = ui_len(ctx, 8);    // gap from the view's right edge and from the footer
    const int stripe = ui_len(ctx, 3);    // the accent stripe along the top
    const int radius = ui_len(ctx, 6);

    int tw = 0, th = 0;
    const int badge = clipboard_badge_side(ctx, &tw, &th);
    char cnt[12], fit[TEXT_FIT_OUT_LEN];
    snprintf(cnt, sizeof(cnt), "%d", ctx->clipboard.clip.count);
    if (f) ui_fit_text(ctx, f, cnt, UI_DIM_MAX, false, fit);
    SDL_Rect box = { ctx->render.view_w - badge - margin,
                     ctx->render.view_h - ui_footer_bar_h(ctx) - badge - margin, badge, badge };
    if (box.x < 0) box.x = 0;
    if (box.y < 0) box.y = 0;

    // A rounded box in the modal colours, an accent stripe along its top, a thin edge
    ui_fill_round_rect(ctx, &box, radius, P->modal_fill);
    SDL_Rect top = { box.x + radius, box.y, SDL_max(0, badge - 2 * radius), stripe };
    SDL_SetRenderDrawColor(rend, P->modal_stripe.r, P->modal_stripe.g, P->modal_stripe.b, 255);
    SDL_RenderFillRect(rend, &top);
    ui_stroke_round_rect(ctx, &box, radius, ui_len(ctx, 1), P->modal_edge);

    // Icon: top-left below the stripe, tinted with the text colour if icons follow the theme
    if (clip_icon) {
        SDL_Rect ir = { box.x + pad, box.y + stripe + pad, ico, ico };
        SDL_SetTextureAlphaMod(clip_icon, 255);
        if (ctx->config.cfg.tint_icons) SDL_SetTextureColorMod(clip_icon, P->modal_text.r, P->modal_text.g, P->modal_text.b);
        SDL_RenderCopy(rend, clip_icon, NULL, &ir);
        SDL_SetTextureColorMod(clip_icon, 255, 255, 255);
    }

    // Count: bottom-right with padding
    if (f) draw_txt(f, fit, box.x + badge - tw - pad, box.y + badge - th - pad, P->modal_warn);
}

void explorer_draw(AppContext *ctx) {
    const FlatPalette *P = ui_flat_palette(ctx);
    SDL_SetRenderDrawColor(ctx->render.renderer, P->page.r, P->page.g, P->page.b, 255);
    SDL_RenderClear(ctx->render.renderer);

    // Everything is laid out in the view actually rendered (render.view_w/h)
    ExpMetrics m;
    ExpLayout L;
    explorer_current_layout(ctx, &m, &L);

    int p_begin, p_end;
    explorer_visible_panes(ctx, &p_begin, &p_end);
    for (int p = p_begin; p < p_end; p++)
        draw_pane(ctx, &L, &m, P, p - p_begin, p);
    if (L.panes == 2) fill(ctx->render.renderer, &L.divider, P->rule);

    draw_footer(ctx, &L, &m, P);
    draw_clipboard_badge(ctx);
}
