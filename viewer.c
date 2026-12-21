// viewer.c — text file viewer / editor for vTree
// -----------------------------------------------------------------------------
// Layout:
//   header bar  (filename + modified flag)
//   line area   (monospaced lines, scrollable)
//   footer bar  (line:col info + key hints)
//
// Gamepad controls (default bindings):
//   D-pad Up/Dn       move the cursor one line
//   D-pad Left/Right  previous / next search match; with no matches and no
//                     unsaved changes, pan long lines
//   L1/R1             page up / page down
//   A                 edit the current line (not if view-only)
//   B                 close viewer, return to explorer
//   Y (menu)          line menu: new, duplicate, delete, search; if view-only,
//                     search
//   X                 toggle case-sensitive search
//   Start             save the file (only if modified)
//
// Line edit: the on-screen keyboard opens pre-filled with the current line's
// text. On confirm the edited line replaces it in the buffer.
// -----------------------------------------------------------------------------

#include "viewer.h"
#include "dialogs.h"
#include "fileop.h"
#include "fonts.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
#define TV_MAX_LINES   8192
#define TV_MAX_LINE_LEN 1024
#define TV_MAX_BYTES   (2 * 1024 * 1024)   // 2 MB load cap; larger files load view-only

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef struct {
    char   path[MAX_PATH];
    char   lines[TV_MAX_LINES][TV_MAX_LINE_LEN]; // line storage
    int    line_count;
    int    top_line;      // first visible line index
    int    cur_line;      // cursor line index
    int    x_off;         // horizontal pixel scroll offset (read mode only)
    bool   modified;
    bool   read_only;     // set if file couldn't be opened for writing
    bool   truncated;     // file not held exactly (byte/line cap, over-long line, short read) — forces read_only
    bool   crlf[TV_MAX_LINES]; // line ended in "\r\n" in the file (written back the same way)
} TextViewState;

static TextViewState tv;

// Line editing uses the on-screen keyboard: the viewer raises a pending flag,
// main.c opens the keyboard with osk_enter_tv(), and the edited line comes back
// through viewer_osk_commit().
static bool   tv_osk_pending = false;   // OSK was opened for a line edit
static int    tv_osk_line    = -1;      // which line is being edited

// Search state
static char  tv_search_query[256];
static int   tv_search_results[TV_MAX_LINES];
static int   tv_search_count    = 0;
static int   tv_search_idx      = -1;
static bool  tv_search_no_match = false;
static bool  tv_search_osk_pending = false;
static bool  tv_search_case     = false;  // false = case-insensitive (default); persists across files

// Footer notice: the current line is too long for the on-screen keyboard buffer.
// Set when Edit is refused; cleared on the next button press or file open.
static bool tv_notice_line_too_long = false;

// Line-ops menu state
static bool tv_menu_open   = false;
static int  tv_menu_sel    = 0;         // 0=New Line, 1=Duplicate, 2=Delete, 3=Search
static bool tv_confirm_del = false;     // waiting for yes/no on non-empty line delete

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Actual row height — uses TTF metrics so descenders (g,y,p…) never clip
static int tv_item_h(AppContext *ctx) {
    return (ctx->render.font_list ? TTF_FontHeight(ctx->render.font_list) : ctx->render.ui.font_px[UI_FONT_LIST]) + ui_len(ctx, 4);
}

// Count visible lines that fit on screen
static int tv_visible_lines(AppContext *ctx) {
    int head_h = ui_header_bar_h(ctx);
    int foot_h = ui_footer_bar_h(ctx);
    const int vis = (ctx->render.view_h - head_h - foot_h) / tv_item_h(ctx);
    return vis < 1 ? 1 : vis;          // (a screen too short for a line still scrolls by one)
}

// Sync search index to the last match at or before cur_line
static void tv_sync_search_idx(void) {
    if (tv_search_count == 0) return;
    tv_search_idx = 0;
    for (int i = 0; i < tv_search_count; i++) {
        if (tv_search_results[i] <= tv.cur_line) tv_search_idx = i;
        else break;
    }
}

// Clamp scroll so cursor is always visible
static void tv_clamp_scroll(AppContext *ctx) {
    int vis = tv_visible_lines(ctx);
    if (tv.cur_line < tv.top_line)
        tv.top_line = tv.cur_line;
    if (tv.cur_line >= tv.top_line + vis)
        tv.top_line = tv.cur_line - vis + 1;
    if (tv.top_line < 0) tv.top_line = 0;
    if (tv.top_line > tv.line_count - 1)
        tv.top_line = SDL_max(0, tv.line_count - 1);
}

// Split raw file data into lines (handles \r\n and \n). A '\r' is stripped only
// when it directly precedes '\n' (recorded in tv.crlf); any other '\r' stays in
// the text. The final unterminated line has no ending of its own: it takes the
// previous line's flag so a line added after it is written with a matching ending.
// A line that does not fit sets tv.truncated (file is then view-only).
static void tv_split_lines(const char *data, size_t len) {
    tv.line_count = 0;
    int lstart = 0;
    for (int i = 0; i <= (int)len; i++) {
        bool eol = (i == (int)len) || (data[i] == '\n');
        if (eol) {
            int llen = i - lstart;
            bool cr = false;
            if (i < (int)len) {
                if (llen > 0 && data[i - 1] == '\r') { llen--; cr = true; }   // strip \r of \r\n
            } else {
                cr = (tv.line_count > 0) && tv.crlf[tv.line_count - 1];
            }
            if (llen > TV_MAX_LINE_LEN - 1) { llen = TV_MAX_LINE_LEN - 1; tv.truncated = true; }
            memcpy(tv.lines[tv.line_count], data + lstart, llen);
            tv.lines[tv.line_count][llen] = '\0';
            tv.crlf[tv.line_count] = cr;
            tv.line_count++;
            lstart = i + 1;
            if (tv.line_count >= TV_MAX_LINES) { if (i < (int)len) tv.truncated = true; break; }
        }
    }
    if (tv.line_count == 0) {
        tv.lines[0][0] = '\0';
        tv.line_count  = 1;
    }
}

// Rebuild raw text from lines and write to disk
static bool tv_save(void) {
    // Atomic save: write to a temp file, fsync, then rename over the original so
    // a crash or full disk mid-write can't leave a truncated/corrupt file. (A
    // symlink path is replaced by a regular file — acceptable for this editor.)
    char tmp[MAX_PATH];
    if (snprintf(tmp, sizeof(tmp), "%s.vtree_tmp", tv.path) >= (int)sizeof(tmp)) {
        vtree_log("[viewer] save FAILED: temp path too long: %s\n", tv.path);
        return false;
    }
    struct stat ost;
    bool have_mode = (stat(tv.path, &ost) == 0);

    FILE *f = fopen(tmp, "w");
    if (!f) {
        vtree_log("[viewer] save FAILED: %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        return false;
    }
    for (int i = 0; i < tv.line_count; i++) {
        fputs(tv.lines[i], f);
        if (i < tv.line_count - 1) fputs(tv.crlf[i] ? "\r\n" : "\n", f);
    }
    bool ok = (fflush(f) == 0) && (ferror(f) == 0) && (fsync(fileno(f)) == 0);
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        vtree_log("[viewer] save FAILED (write): %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        unlink(tmp);
        return false;
    }
    if (have_mode) chmod(tmp, ost.st_mode & 07777);   // preserve original permissions
    if (rename(tmp, tv.path) != 0) {
        vtree_log("[viewer] save FAILED (rename): %s -> %s (errno %d: %s)\n",
                  tmp, tv.path, errno, strerror(errno));
        unlink(tmp);
        return false;
    }
    vtree_log("[viewer] saved: %s  (%d lines)\n", tv.path, tv.line_count);
    return true;
}

// Save and, if that fails, say so.  The buffer is kept either way.
static bool tv_save_or_report(AppContext *ctx) {
    bool ok = tv_save();
    if (ok) tv.modified = false;
    else    dialogs_message_open(ctx, tr("Error_SaveTitle"), tr("Error_SaveFailed"));
    return ok;
}

// The next bytes of f are exactly s, which is shorter than TV_MAX_LINE_LEN
static bool tv_next_is(FILE *f, const char *s) {
    char got[TV_MAX_LINE_LEN];
    size_t n = strlen(s);
    return fread(got, 1, n, f) == n && memcmp(got, s, n) == 0;
}

// Whether closing now would lose something: tv_save() would write other bytes
// than the file holds.  tv.modified alone does not say so (a line confirmed
// unchanged, or added and deleted again).  A file that cannot be read back
// counts as different.
static bool tv_has_unsaved(void) {
    if (!tv.modified || tv.read_only) return false;
    struct stat st;
    if (stat(tv.path, &st) != 0 || !S_ISREG(st.st_mode)) return true;
    FILE *f = fopen(tv.path, "rb");
    if (!f) return true;
    bool same = true;
    for (int i = 0; i < tv.line_count && same; i++) {
        same = tv_next_is(f, tv.lines[i]);
        if (same && i < tv.line_count - 1) same = tv_next_is(f, tv.crlf[i] ? "\r\n" : "\n");
    }
    same = same && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return !same;
}

// The answer to the "save before closing?" prompt
static void tv_answer_unsaved(AppContext *ctx, SDL_GameControllerButton btn) {
    switch (dialogs_unsaved_handle_button(ctx, btn)) {
    case DIALOGS_UNSAVED_SAVE:
        if (tv_save_or_report(ctx)) ctx->explorer.current_mode = MODE_EXPLORER;
        break;
    case DIALOGS_UNSAVED_DISCARD:
        ctx->explorer.current_mode = MODE_EXPLORER;
        break;
    case DIALOGS_UNSAVED_CANCEL:
    case DIALOGS_UNSAVED_WAIT:
        break;
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void viewer_open(AppContext *ctx, const char *path) {
    memset(&tv, 0, sizeof(tv));
    copy_str(tv.path, path, sizeof(tv.path));
    tv.top_line   = 0;
    tv.cur_line   = 0;
    tv.modified   = false;
    tv_osk_pending = false;
    tv_osk_line   = -1;
    tv_menu_open   = false;
    tv_confirm_del = false;
    tv_search_query[0]  = '\0';
    tv_search_count     = 0;
    tv_search_idx       = -1;
    tv_search_no_match  = false;
    tv_search_osk_pending = false;
    tv_notice_line_too_long = false;

    // Read the file
    FILE *f = fopen(path, "rb");
    if (!f) {
        vtree_log("[viewer] open FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        strncpy(tv.lines[0], "[could not open file]", TV_MAX_LINE_LEN - 1);
        tv.line_count = 1;
        tv.read_only  = true;
        ctx->explorer.current_mode  = MODE_VIEW_TEXT;
        return;
    }
    fseeko(f, 0, SEEK_END);
    off_t fsz = ftello(f);       // 64-bit with _FILE_OFFSET_BITS=64 (correct on armhf)
    rewind(f);
    if (fsz < 0) fsz = 0;        // non-seekable / ftello error

    // Clamp to a sane limit — we're not a full editor for 500 MB logs. Over the
    // cap the file loads view-only so a save can never truncate it to the
    // loaded prefix.
    bool byte_capped = (fsz > TV_MAX_BYTES);
    if (fsz > TV_MAX_BYTES) fsz = TV_MAX_BYTES;
    char *buf = malloc(fsz + 1);
    if (!buf) { fclose(f); tv.read_only = true; ctx->explorer.current_mode = MODE_VIEW_TEXT; return; }
    size_t got = fread(buf, 1, fsz, f);
    bool short_read = (got < (size_t)fsz) || ferror(f);
    // Size said "fsz bytes" but more data follows (size unknown or file grew,
    // e.g. /proc files report 0): not fully loaded either.
    if (!short_read && !byte_capped && fgetc(f) != EOF) short_read = true;
    fclose(f);
    buf[got] = '\0';

    // Embedded NUL: the text would be cut at the NUL on display and save, so the
    // file must not be saved from this buffer.
    bool has_nul = (memchr(buf, '\0', got) != NULL);

    tv_split_lines(buf, got);   // sets tv.truncated if a line or the line cap was hit
    free(buf);
    if (byte_capped || short_read) tv.truncated = true;

    // A file that didn't load exactly is view-only — saving would change or drop data.
    tv.read_only = tv.truncated || has_nul || (access(path, W_OK) != 0);

    vtree_log("[viewer] opened: %s  size=%lld bytes  lines=%d%s\n",
              path, (long long)fsz, tv.line_count, tv.read_only ? "  [read-only]" : "");

    ctx->explorer.current_mode = MODE_VIEW_TEXT;
}

void viewer_close(AppContext *ctx) {
    (void)ctx;
    tv_osk_pending = false;
    tv_menu_open   = false;
    tv_confirm_del = false;
    tv_search_query[0]  = '\0';
    tv_search_count     = 0;
    tv_search_idx       = -1;
    tv_search_no_match  = false;
    tv_search_osk_pending = false;
}

// Called by osk_confirm() (keyboard.c) with the edited line.
void viewer_osk_commit(AppContext *ctx, const char *new_text) {
    // A line confirmed as it was is not a change
    if (tv_osk_line >= 0 && tv_osk_line < tv.line_count
        && strcmp(tv.lines[tv_osk_line], new_text) != 0) {
        vtree_log("[viewer] line %d edited\n", tv_osk_line + 1);
        strncpy(tv.lines[tv_osk_line], new_text, TV_MAX_LINE_LEN - 1);
        tv.lines[tv_osk_line][TV_MAX_LINE_LEN - 1] = '\0';
        tv.modified = true;
    }
    tv_osk_pending = false;
    tv_osk_line    = -1;
    ctx->explorer.current_mode   = MODE_VIEW_TEXT;
}

bool viewer_osk_is_pending(void) { return tv_osk_pending; }
int  viewer_osk_line_index(void) { return tv_osk_line; }

// Read-only accessor for a line's text — used by main.c to seed the OSK
const char *viewer_get_line(int idx) {
    if (idx < 0 || idx >= tv.line_count) return "";
    return tv.lines[idx];
}

bool        viewer_search_osk_is_pending(void) {
    if (!tv_search_osk_pending) return false;
    tv_search_osk_pending = false;  // consume — prevents re-trigger after OSK cancel
    return true;
}
const char *viewer_search_current_query(void)  { return tv_search_query; }

void viewer_search_commit(AppContext *ctx, const char *query) {
    tv_search_osk_pending = false;
    if (!query || query[0] == '\0') {
        tv_search_query[0] = '\0';
        tv_search_count    = 0;
        tv_search_idx      = -1;
        tv_search_no_match = false;
        ctx->explorer.current_mode       = MODE_VIEW_TEXT;
        return;
    }

    bool same_query = (strcmp(query, tv_search_query) == 0);
    // The case toggle (X) searches again with tv_search_query itself, which
    // strncpy must not be given as both source and destination.
    if (query != tv_search_query) {
        strncpy(tv_search_query, query, 255);
        tv_search_query[255] = '\0';
    }

    // Rebuild match list
    size_t qlen = strlen(tv_search_query);
    int (*cmp)(const char *, const char *, size_t) = tv_search_case ? strncmp : strncasecmp;
    tv_search_count = 0;
    for (int i = 0; i < tv.line_count && tv_search_count < TV_MAX_LINES; i++) {
        const char *p = tv.lines[i];
        bool found = false;
        while (*p && !found) {
            if (cmp(p, tv_search_query, qlen) == 0) found = true;
            else p++;
        }
        if (found) tv_search_results[tv_search_count++] = i;
    }

    if (tv_search_count == 0) {
        tv_search_idx      = -1;
        tv_search_no_match = true;
        ctx->explorer.current_mode       = MODE_VIEW_TEXT;
        return;
    }

    tv_search_no_match = false;
    if (same_query) {
        // Advance to next match after current cursor line (wrap)
        int next = -1;
        for (int i = 0; i < tv_search_count; i++) {
            if (tv_search_results[i] > tv.cur_line) { next = i; break; }
        }
        tv_search_idx = (next >= 0) ? next : 0;
    } else {
        // Find first match at or after current cursor line
        int first = 0;
        for (int i = 0; i < tv_search_count; i++) {
            if (tv_search_results[i] >= tv.cur_line) { first = i; break; }
        }
        tv_search_idx = first;
    }

    tv.cur_line = tv_search_results[tv_search_idx];
    tv_clamp_scroll(ctx);
    ctx->explorer.current_mode = MODE_VIEW_TEXT;
}

// ---------------------------------------------------------------------------
// Line operations
// ---------------------------------------------------------------------------

static void tv_op_new_line(AppContext *ctx) {
    if (tv.line_count >= TV_MAX_LINES) return;
    int ins = tv.cur_line + 1;
    for (int i = tv.line_count; i > ins; i--) {
        memcpy(tv.lines[i], tv.lines[i - 1], TV_MAX_LINE_LEN);
        tv.crlf[i] = tv.crlf[i - 1];
    }
    tv.lines[ins][0] = '\0';
    tv.crlf[ins] = tv.crlf[tv.cur_line];
    tv.line_count++;
    tv.cur_line = ins;
    tv.modified = true;
    tv_clamp_scroll(ctx);
}

static void tv_op_duplicate_line(AppContext *ctx) {
    if (tv.line_count >= TV_MAX_LINES) return;
    int ins = tv.cur_line + 1;
    for (int i = tv.line_count; i > ins; i--) {
        memcpy(tv.lines[i], tv.lines[i - 1], TV_MAX_LINE_LEN);
        tv.crlf[i] = tv.crlf[i - 1];
    }
    memcpy(tv.lines[ins], tv.lines[tv.cur_line], TV_MAX_LINE_LEN);
    tv.crlf[ins] = tv.crlf[tv.cur_line];
    tv.line_count++;
    tv.cur_line = ins;
    tv.modified = true;
    tv_clamp_scroll(ctx);
}

static void tv_op_delete_line(AppContext *ctx) {
    // Deleting the only line when it is empty leaves the buffer as it was
    if (tv.line_count == 1 && tv.lines[0][0] == '\0') return;
    for (int i = tv.cur_line; i < tv.line_count - 1; i++) {
        memcpy(tv.lines[i], tv.lines[i + 1], TV_MAX_LINE_LEN);
        tv.crlf[i] = tv.crlf[i + 1];
    }
    tv.line_count--;
    if (tv.line_count == 0) { tv.lines[0][0] = '\0'; tv.line_count = 1; }
    if (tv.cur_line >= tv.line_count) tv.cur_line = tv.line_count - 1;
    tv.modified = true;
    tv_clamp_scroll(ctx);
}

// ---------------------------------------------------------------------------
// Menu overlay draw (called from viewer_draw when tv_menu_open)
// ---------------------------------------------------------------------------

#define TV_MENU_ITEMS 4
static const char *tv_menu_labels[TV_MENU_ITEMS] = {
    "Viewer_MenuNewLine",
    "Viewer_MenuDuplicate",
    "Viewer_MenuDelete",
    "Viewer_MenuSearch",
};

static void tv_draw_menu(AppContext *ctx) {
    // The line menu as a Flat list modal, like the explorer's menu: the title, the four rows and,
    // while a delete awaits its confirmation, the confirmation in the hint band (in the warning
    // colour, with the Delete row in it too)
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    FlatRow rows[TV_MENU_ITEMS];
    const char *title = tr("Viewer_MenuTitle");
    int content = 0;
    if (ctx->render.font_header) { char o[TEXT_FIT_OUT_LEN]; content = ui_fit_text(ctx, ctx->render.font_header, title, UI_DIM_MAX, false, o); }
    for (int i = 0; i < TV_MENU_ITEMS; i++) {
        rows[i] = (FlatRow){ NULL, tr(tv_menu_labels[i]), false, false, tv_confirm_del && i == 2, false };
        if (ctx->render.font_menu) {
            char o[TEXT_FIT_OUT_LEN];
            content = SDL_max(content, ui_fit_text(ctx, ctx->render.font_menu, rows[i].label, UI_DIM_MAX, false, o));
        }
    }
    // The confirmation text is built whether or not a delete is pending, so the box is as wide as the
    // confirmation needs all the time (it does not change size when the confirmation starts or ends,
    // and the hint is not clipped)
    // (Confirm and Back, as the handler reads them; Menu also cancels, but is not shown.  Everything is
    // protected: a confirmation is never cut or partly dropped)
    const HintSpec del_hs = { tr("Hint_Txt_DeleteConfirm"), NULL, { 0, false, true }, true };
    const int hint_w = ui_hint_width(ctx, &del_hs);
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 300), .content_w = content, .hint_w = hint_w,
                                 // (the hint band is kept for as long as the menu is open, so the box does not
                                 // change size when a delete confirmation starts or ends; the confirmation is
                                 // never dropped for lack of room)
                                 .has_title = true, .has_hint = true, .protect_hint = tv_confirm_del,
                                 .rows = TV_MENU_ITEMS, .sel = tv_menu_sel };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_list_rows(ctx, &mod, rows, TV_MENU_ITEMS, tv_menu_sel);
    if (tv_confirm_del) ui_flat_hints(ctx, &mod, &del_hs);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void viewer_handle_button(AppContext *ctx,
                          SDL_GameControllerButton btn,
                          Uint32 now) {
    (void)now;

    tv_notice_line_too_long = false;   // any button press dismisses the notice

    if (dialogs_dismiss(ctx)) return;  // "could not save" box
    if (dialogs_unsaved_is_active(ctx)) { tv_answer_unsaved(ctx, btn); return; }

    // ── Menu overlay input ────────────────────────────────────────────────────
    if (tv_menu_open) {
        if (tv_confirm_del) {
            // Waiting for delete confirmation
            if (btn == ctx->config.cfg.k_confirm) {
                tv_op_delete_line(ctx);
                tv_confirm_del = false;
                tv_menu_open   = false;
            } else if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
                tv_confirm_del = false;
                tv_menu_open   = false;
            }
            return;
        }
        if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
            tv_menu_open = false;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
            tv_menu_sel = (tv_menu_sel - 1 + TV_MENU_ITEMS) % TV_MENU_ITEMS;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
            tv_menu_sel = (tv_menu_sel + 1) % TV_MENU_ITEMS;
        } else if (btn == ctx->config.cfg.k_confirm) {
            if (tv_menu_sel == 0) {         // New Line
                tv_op_new_line(ctx);
                tv_menu_open = false;
            } else if (tv_menu_sel == 1) {  // Duplicate Line
                tv_op_duplicate_line(ctx);
                tv_menu_open = false;
            } else if (tv_menu_sel == 2) {  // Delete Line
                if (tv.lines[tv.cur_line][0] == '\0') {
                    tv_op_delete_line(ctx);    // empty line — delete immediately
                    tv_menu_open = false;
                } else {
                    tv_confirm_del = true;  // non-empty — ask first
                }
            } else if (tv_menu_sel == 3) {  // Search
                tv_search_osk_pending = true;
                tv_search_no_match    = false;
                tv_menu_open          = false;
            }
        }
        return;
    }

    if (btn == ctx->config.cfg.k_back) {
        if (tv_has_unsaved()) dialogs_unsaved_open(ctx);
        else                  ctx->explorer.current_mode = MODE_EXPLORER;
        return;
    }

    if (btn == ctx->config.cfg.k_menu && tv.read_only) {
        tv_search_osk_pending = true;
        tv_search_no_match    = false;
        return;
    }

    if (btn == ctx->config.cfg.k_menu && !tv.read_only) {
        tv_menu_open   = true;
        tv_menu_sel    = 0;
        tv_confirm_del = false;
        return;
    }

    if (btn == SDL_CONTROLLER_BUTTON_START) {
        if (tv.modified && !tv.read_only) tv_save_or_report(ctx);
        return;
    }

    if (btn == ctx->config.cfg.k_confirm && !tv.read_only) {
        // The OSK buffer holds sizeof buf - 1 characters; a longer line would be
        // cut on commit, so refuse to open it rather than lose the tail.
        size_t osk_max = sizeof(ctx->input.osk.buf) - 1;
        if (strlen(tv.lines[tv.cur_line]) > osk_max) {
            tv_notice_line_too_long = true;
            return;
        }
        tv_osk_pending = true;
        tv_osk_line    = tv.cur_line;
        return;
    }

    if (btn == SDL_CONTROLLER_BUTTON_X) {
        tv_search_case     = !tv_search_case;
        tv_search_no_match = false;
        if (tv_search_query[0] != '\0')
            viewer_search_commit(ctx, tv_search_query);
        return;
    }

    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        tv.cur_line--;
        if (tv.cur_line < 0) tv.cur_line = 0;
        tv_clamp_scroll(ctx);
        tv_sync_search_idx();
    }
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        tv.cur_line++;
        if (tv.cur_line >= tv.line_count) tv.cur_line = tv.line_count - 1;
        tv_clamp_scroll(ctx);
        tv_sync_search_idx();
    }
    else if (btn == ctx->config.cfg.k_pgup) {
        int vis = tv_visible_lines(ctx);
        tv.top_line = SDL_max(0, tv.top_line - vis);
        tv.cur_line = tv.top_line;
        tv_clamp_scroll(ctx);
        tv_sync_search_idx();
    }
    else if (btn == ctx->config.cfg.k_pgdn) {
        int vis = tv_visible_lines(ctx);
        tv.top_line = SDL_min(SDL_max(0, tv.line_count - vis), tv.top_line + vis);
        tv.cur_line = tv.top_line;
        tv_clamp_scroll(ctx);
        tv_sync_search_idx();
    }
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
        if (tv_search_count > 0) {
            int prev = tv_search_count - 1;
            for (int i = tv_search_count - 1; i >= 0; i--) {
                if (tv_search_results[i] < tv.cur_line) { prev = i; break; }
            }
            tv_search_idx = prev;
            tv.cur_line   = tv_search_results[prev];
            tv_clamp_scroll(ctx);
        } else if (!tv.modified) {
            int step = (ctx->render.font_list ? TTF_FontHeight(ctx->render.font_list) : ctx->render.ui.font_px[UI_FONT_LIST]) * 4;
            tv.x_off = SDL_max(0, tv.x_off - step);
        }
    }
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
        if (tv_search_count > 0) {
            int next = 0;
            for (int i = 0; i < tv_search_count; i++) {
                if (tv_search_results[i] > tv.cur_line) { next = i; break; }
            }
            tv_search_idx = next;
            tv.cur_line   = tv_search_results[next];
            tv_clamp_scroll(ctx);
        } else if (!tv.modified) {
            int step = (ctx->render.font_list ? TTF_FontHeight(ctx->render.font_list) : ctx->render.ui.font_px[UI_FONT_LIST]) * 4;
            tv.x_off += step;
        }
    }
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
// draw_txt renders its whole string into one texture, which fails (nothing is
// drawn) beyond the GPU's maximum texture width. A line wider than the screen is
// therefore cut to the code points that can be seen before it is passed on.

// Cuts are made with utf8_next(), which groups bytes as SDL_ttf's decoder does,
// so a cut never changes how invalid UTF-8 is shown.

// Longest line after tab expansion, including the NUL
#define TV_EXPANDED_LEN ((TV_MAX_LINE_LEN - 1) * RENDER_TAB_STOP + 1)

// Pixel width of line[from..to). line[to] is NUL-terminated for the call and restored.
static int tv_span_w(TTF_Font *f, char *line, size_t from, size_t to) {
    char saved = line[to];
    int  w = 0;
    line[to] = '\0';
    if (TTF_SizeUTF8(f, line + from, &w, NULL) != 0) w = 0;
    line[to] = saved;
    return w;
}

// End offset of the first code point that makes the span starting at `from`
// wider than `limit` pixels, or 0 if the rest of the line fits. Probes in
// doubling steps so the cost follows the answer's position, not the line length.
static size_t tv_first_over(TTF_Font *f, char *line, size_t from, size_t len, int limit) {
    size_t lo = from, hi = from;    // span [from,lo) fits
    for (int step = 32; ; step *= 2) {
        for (int k = 0; k < step && hi < len; k++) hi = utf8_next(line, hi, len);
        if (tv_span_w(f, line, from, hi) > limit) break;
        if (hi >= len) return 0;
        lo = hi;
    }
    // Bisect between lo (fits) and hi (too wide) on code point boundaries
    for (;;) {
        size_t next = utf8_next(line, lo, len);
        if (next >= hi) return hi;
        size_t mid = next, target = lo + (hi - lo) / 2;
        while (mid < target) mid = utf8_next(line, mid, len);
        if (mid >= hi) mid = next;
        if (tv_span_w(f, line, from, mid) > limit) hi = mid;
        else                                       lo = mid;
    }
}

// draw_txt() for line[from..to), restoring line[to] afterwards. draw_txt keys its
// cache on MAX_PATH - 1 bytes, so a longer piece (only possible after tab
// expansion) is cut to that, lest it match another string with the same start.
static void tv_draw_span(TTF_Font *f, char *line, size_t from, size_t to,
                         int x, int y, SDL_Color col) {
    if (to - from > MAX_PATH - 1) {
        size_t end = from;
        for (size_t next; (next = utf8_next(line, end, to)) - from <= MAX_PATH - 1; )
            end = next;
        to = end;
    }
    char saved = line[to];
    line[to] = '\0';
    draw_txt(f, line + from, x, y, col);
    line[to] = saved;
}

// Draw one text line panned by tv.x_off; the caller has set the clip rect.
static void tv_draw_line(AppContext *ctx, char *line, int text_x, int y,
                         int clip_w, SDL_Color col) {
    TTF_Font *f   = ctx->render.font_list;
    int       x   = text_x - tv.x_off;
    size_t    len = strlen(line);

    // Tabs are shown as spaces: from here on work on an expanded copy, so the
    // tab stops are counted from the start of the line however far it is panned
    char expanded[TV_EXPANDED_LEN];
    if (memchr(line, '\t', len)) {
        len  = expand_tabs(expanded, sizeof(expanded), line, len);
        line = expanded;
    }

    // No wider than the screen: draw it whole
    if (!f || !tv_first_over(f, line, 0, len, ctx->render.view_w)) {
        tv_draw_span(f, line, 0, len, x, y, col);
        return;
    }

    // Extend the slice this far beyond both edges, so that glyphs and combining
    // marks overhanging into view from just outside it are still drawn
    int margin = TTF_FontHeight(f);

    // First code point reaching into the left margin; none = panned past the end
    size_t over = tv_first_over(f, line, 0, len, SDL_max(0, tv.x_off - margin));
    if (!over) return;
    size_t first = 0;
    for (size_t i = 0; i < over; i = utf8_next(line, i, len)) first = i;

    // Width of the skipped prefix, taken as the difference of two spans ending in
    // the same glyph so that kerning at the cut and glyph overhang are allowed for
    int skip = 0;
    if (first > 0) {
        size_t n = utf8_next(line, first, len);
        skip = tv_span_w(f, line, 0, n) - tv_span_w(f, line, first, n);
    }

    size_t end = tv_first_over(f, line, first, len, tv.x_off - skip + clip_w + margin);
    if (!end) end = len;

    tv_draw_span(f, line, first, end, x + skip, y, col);
}

void viewer_draw(AppContext *ctx) {
    SDL_SetRenderDrawColor(ctx->render.renderer, ctx->config.cfg.theme.bg.r, ctx->config.cfg.theme.bg.g, ctx->config.cfg.theme.bg.b, 255);
    SDL_RenderClear(ctx->render.renderer);

    int head_h = ui_header_bar_h(ctx);
    int item_h = tv_item_h(ctx);
    int vis    = tv_visible_lines(ctx);

    // ── Header ───────────────────────────────────────────────────────────────
    const FlatPalette *P = ui_flat_palette(ctx);

    // Filename (basename only to save space), then "L n/m" at the right in the dim colour
    const char *bname = strrchr(tv.path, '/');
    bname = bname ? bname + 1 : tv.path;
    // The markers (modified, too large, read-only) are drawn whole after the name; only the name is cut
    char tag[96];
    snprintf(tag, sizeof(tag), "%s%s",
             tv.modified   ? tr("Viewer_Modified") : "",
             tv.truncated  ? tr("Viewer_TooLarge")
                           : (tv.read_only ? tr("Viewer_ReadOnly") : ""));
    const int edge6 = ui_len(ctx, 6), edge8 = ui_len(ctx, 8), len4 = ui_len(ctx, 4), len2 = ui_len(ctx, 2);
    char pos[32]; snprintf(pos, sizeof(pos), "L%d/%d", tv.cur_line + 1, tv.line_count);
    ui_flat_page_header(ctx, 0, head_h, ctx->render.view_w, bname, tag, pos, NULL);

    // ── Line area ────────────────────────────────────────────────────────────
    // The gutter for line numbers: 4 list-font px per character cell as before (which
    // follows the font and the screen), and never narrower than the widest line number
    // measured in the font (a file of many lines, or a font with wide digits) plus a gap.
    int line_num_w = ctx->render.ui.font_px[UI_FONT_LIST] * 4;
    {
        // A worst-case digit string as wide as the line count (at least 4 digits), not
        // the number itself: the same width for every file of that many digits.  It is
        // measured again only when the digit count or the fonts change.
        int digits = 4;
        for (int n = tv.line_count; n >= 10000; n /= 10) digits++;
        static int      meas_digits = -1, meas_w;
        static unsigned meas_gen;
        const unsigned gen = fonts_main_generation();
        if (meas_digits != digits || meas_gen != gen) {
            char widest[16];
            for (int i = 0; i < digits && i < (int)sizeof(widest) - 1; i++) widest[i] = '8';
            widest[digits < (int)sizeof(widest) ? digits : (int)sizeof(widest) - 1] = '\0';
            meas_w = 0;
            if (ctx->render.font_list) TTF_SizeUTF8(ctx->render.font_list, widest, &meas_w, NULL);
            meas_digits = digits; meas_gen = gen;
        }
        if (meas_w + edge8 > line_num_w) line_num_w = meas_w + edge8;
    }
    int text_x     = edge6 + line_num_w;

    for (int i = 0; i < vis + 1; i++) {
        int li = tv.top_line + i;
        if (li >= tv.line_count) break;
        int ry = head_h + i * item_h;

        // (no alternating row tint: the Flat look has none)
        // Search match tint (drawn before cursor highlight so cursor wins)
        if (tv_search_count > 0 && li != tv.cur_line) {
            bool is_match = false;
            for (int m = 0; m < tv_search_count; m++)
                if (tv_search_results[m] == li) { is_match = true; break; }
            if (is_match) {
                SDL_SetRenderDrawBlendMode(ctx->render.renderer, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(ctx->render.renderer,
                    ctx->config.cfg.theme.marked.r, ctx->config.cfg.theme.marked.g, ctx->config.cfg.theme.marked.b, 60);
                SDL_Rect sr = {0, ry, ctx->render.view_w, item_h};
                SDL_RenderFillRect(ctx->render.renderer, &sr);
                SDL_SetRenderDrawBlendMode(ctx->render.renderer, SDL_BLENDMODE_NONE);
            }
        }
        // Cursor row highlight
        if (li == tv.cur_line) {
            // The selection fill with the accent bar at the left, as the explorer's selected row
            SDL_SetRenderDrawColor(ctx->render.renderer, P->sel_fill.r, P->sel_fill.g, P->sel_fill.b, 255);
            SDL_Rect cr = {0, ry, ctx->render.view_w, item_h};
            SDL_RenderFillRect(ctx->render.renderer, &cr);
            SDL_SetRenderDrawColor(ctx->render.renderer, P->sel_accent.r, P->sel_accent.g, P->sel_accent.b, 255);
            SDL_Rect cb = {0, ry, SDL_min(ui_len(ctx, 3), ctx->render.view_w), item_h};
            SDL_RenderFillRect(ctx->render.renderer, &cb);
        }

        // Line number
        char lnum[12]; snprintf(lnum, sizeof(lnum), "%4d", li + 1);
        draw_txt(ctx->render.font_list, lnum, len4, ry + len2, li == tv.cur_line ? P->sel_dim : P->dim);

        // Line text — offset by x_off for horizontal panning
        SDL_Color tc = li == tv.cur_line ? P->sel_text : P->text;
        SDL_Rect clip = {text_x, ry, ctx->render.view_w - text_x - len4, item_h};
        SDL_RenderSetClipRect(ctx->render.renderer, &clip);
        tv_draw_line(ctx, tv.lines[li], text_x, ry + len2, clip.w, tc);
        SDL_RenderSetClipRect(ctx->render.renderer, NULL);
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    // Hint markup (hint_markup.h).  Start saves only a modified, writable file, and is never dropped then.  With no
    // matches shown the Menu button (Search in a read-only file, the line menu otherwise) is never dropped; while
    // matches are shown the case toggle X is kept instead (Menu is not in those lines).  Confirm (edit line) and Back
    // (close) are not shown.  Match stepping is the D-pad's left and right
    const bool can_save = tv.modified && !tv.read_only;
    const char *hint_key = tv_search_count > 0 ? (can_save ? "Hint_Txt_SearchModified" : "Hint_Txt_Search")
                         : tv.read_only        ? "Hint_Txt_ReadOnly"
                         : can_save            ? "Hint_Txt_Modified" : "Hint_Txt_Edit";
    HintSpec hint_spec = { tr(hint_key), NULL, { 0, false, false }, false };
    hint_spec.prot.protect_keys = tv_search_count > 0 ? (can_save ? HINT_PROT_TXT_SEARCH_SAVE : HINT_PROT_TXT_SEARCH)
                                                      : (can_save ? HINT_PROT_TXT_BROWSE_SAVE : HINT_PROT_TXT_BROWSE);
    // Search status + case indicator — right-aligned in footer (always shown); the hint
    // keeps clear of it, losing whole segments if need be (see ui_draw_footer_hints)
    {
        const char *case_lbl = tv_search_case ? "Aa" : "aa";
        char srch[80];
        if (tv_notice_line_too_long)
            snprintf(srch, sizeof(srch), "%s · %s", tr("Viewer_LineTooLong"), case_lbl);
        else if (tv_search_no_match)
            snprintf(srch, sizeof(srch), "%s · %s", tr("Viewer_SearchNotFound"), case_lbl);
        else if (tv_search_count > 0) {
            char cnt[32];
            snprintf(cnt, sizeof(cnt), tr("Viewer_SearchResult"), tv_search_idx + 1, tv_search_count);
            snprintf(srch, sizeof(srch), "%s · %s", cnt, case_lbl);
        } else {
            snprintf(srch, sizeof(srch), "%s", case_lbl);
        }
        SDL_Color sc = tv_notice_line_too_long ? P->bar_marked :
                       (tv_search_count > 0)  ? P->bar_marked :
                       tv_search_no_match      ? P->bar_text :
                       tv_search_case          ? P->bar_marked : P->bar_text;
        // Measured through the fit cache (UTF-8 safe: the "·" is two bytes), not per frame
        char sfit[TEXT_FIT_OUT_LEN];
        TTF_Font *ff = ctx->render.font_footer ? ctx->render.font_footer : ctx->render.font_list;
        const int sw = ff ? ui_fit_text(ctx, ff, srch, UI_DIM_MAX, false, sfit) : 0;
        const int foot_text_y = ui_draw_footer_hints(ctx, &hint_spec, edge8, ctx->render.view_w, ctx->render.view_h,
                                                     sw + ui_len(ctx, 16));
        if (ff) draw_txt(ff, sfit, ctx->render.view_w - sw - edge8, foot_text_y, sc);
    }

    if (tv_menu_open)
        tv_draw_menu(ctx);

    dialogs_editor_draw(ctx);
}