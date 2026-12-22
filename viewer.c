// viewer.c — text file viewer / editor for vTree
// -----------------------------------------------------------------------------
// Layout:
//   header bar  (filename + modified flag)
//   line area   (monospaced lines, scrollable)
//   footer bar  (line:col info + key hints)
//
// Gamepad controls (default bindings):
//   D-pad Up/Dn       move the cursor one line
//   D-pad Left/Right  previous / next search match; with no matches, pan long
//                     lines
//   L1/R1             page up / page down
//   A                 edit the current line (not if view-only)
//   B                 close viewer, return to explorer
//   Y (menu)          line menu: new, duplicate, delete, search and, for .json
//                     files, format; if view-only, search (.json: menu with
//                     search and format)
//   X                 toggle case-sensitive search
//   Start             save the file (only if modified)
//
// The text is held by text_lines.c: lines of any length and number, limited only
// by the file size cap (TV_MAX_BYTES).
//
// Line edit: the on-screen keyboard opens pre-filled with the current line's
// text. On confirm the edited line replaces it in the buffer.
//
// Format (.json names): the text is re-indented by json_format() and replaces the
// buffer as an unsaved change.  Without write permission it is only a view.
// -----------------------------------------------------------------------------

#include "viewer.h"
#include "dialogs.h"
#include "fileop.h"
#include "fonts.h"
#include "json_format.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "text_lines.h"
#include "ui_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
#define TV_MAX_BYTES   (2 * 1024 * 1024)   // 2 MB load cap; larger files load view-only

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef struct {
    char   path[MAX_PATH];
    TextLines tl;         // the lines; freed by viewer_close()
    int    top_line;      // first visible line index
    int    cur_line;      // cursor line index
    int    x_off;         // horizontal pixel scroll offset
    bool   modified;
    bool   read_only;     // set if file couldn't be opened for writing
    bool   truncated;     // file not held exactly (over the byte cap, short read) — forces read_only
    bool   exact;         // the lines are a complete text (the file's, plus edits or formatting), safe as Format's source
} TextViewState;

static TextViewState tv;

// Line editing uses the on-screen keyboard: the viewer raises a pending flag,
// main.c opens the keyboard with osk_enter_tv(), and the edited line comes back
// through viewer_osk_commit().
static bool   tv_osk_pending = false;   // OSK was opened for a line edit
static int    tv_osk_line    = -1;      // which line is being edited

// Search state.  Which lines match is the match bit of each line, meaningful
// while tv_search_count > 0.
static char  tv_search_query[256];
static int   tv_search_count    = 0;
static int   tv_search_idx      = -1;   // position shown in the footer
static bool  tv_search_no_match = false;
static bool  tv_search_osk_pending = false;
static bool  tv_search_case     = false;  // false = case-insensitive (default); persists across files

// Footer notice (a language key, or NULL): Edit refused for a line too long for
// the on-screen keyboard buffer, a change refused that could take the text past
// TV_MAX_BYTES, or Format found nothing to change.  Cleared on the next button
// press or file open.
static const char *tv_notice_key = NULL;

// Line-ops menu state.  Which items the menu has depends on the file
// (tv_menu_items); tv_menu_sel is a position in that list.
typedef enum {
    TV_ITEM_NEW,
    TV_ITEM_DUPLICATE,
    TV_ITEM_DELETE,
    TV_ITEM_SEARCH,
    TV_ITEM_FORMAT,
    TV_ITEM_COUNT
} TvMenuItem;

static bool tv_menu_open   = false;
static int  tv_menu_sel    = 0;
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

// Set the shown search position to the number of matches up to the cursor
static void tv_sync_search_idx(void) {
    if (tv_search_count == 0) return;
    int upto = 0;
    for (int i = 0; i <= tv.cur_line && i < tv.tl.count; i++) upto += tv.tl.line[i].match;
    tv_search_idx = upto > 0 ? upto - 1 : 0;
}

// The first matching line from `from` on, stepping by dir (1 or -1) and wrapping
// round the file; -1 if there is none
static int tv_find_match(int from, int dir) {
    const int n = tv.tl.count;
    for (int k = 0, i = from; k < n; k++, i += dir) {
        if (i >= n) i = 0;
        if (i < 0)  i = n - 1;
        if (tv.tl.line[i].match) return i;
    }
    return -1;
}

// Clamp scroll so cursor is always visible
static void tv_clamp_scroll(AppContext *ctx) {
    int vis = tv_visible_lines(ctx);
    if (tv.cur_line < tv.top_line)
        tv.top_line = tv.cur_line;
    if (tv.cur_line >= tv.top_line + vis)
        tv.top_line = tv.cur_line - vis + 1;
    if (tv.top_line < 0) tv.top_line = 0;
    if (tv.top_line > tv.tl.count - 1)
        tv.top_line = SDL_max(0, tv.tl.count - 1);
}

static void tv_clear_search(void) {
    tv_search_query[0] = '\0';
    tv_search_count    = 0;
    tv_search_idx      = -1;
    tv_search_no_match = false;
}

// Format is offered for .json names (case ignored)
static bool tv_can_format(void) {
    size_t n = strlen(tv.path);
    return n >= 5 && strcasecmp(tv.path + n - 5, ".json") == 0;
}

// Rebuild raw text from lines and write to disk
static bool tv_save(void) {
    // Atomic save: write to a temp file, fsync, then rename over the original so
    // a crash or full disk mid-write can't leave a truncated/corrupt file. (A
    // symlink path is replaced by a regular file — acceptable for this editor.)
    // mkstemp picks a name that does not exist yet, so no file or symlink already
    // in the folder is overwritten or written through.
    char tmp[MAX_PATH];
    if (snprintf(tmp, sizeof(tmp), "%s.vtXXXXXX", tv.path) >= (int)sizeof(tmp)) {
        vtree_log("[viewer] save FAILED: temp path too long: %s\n", tv.path);
        return false;
    }
    struct stat ost;
    // The original's permissions are preserved; a file that has gone gets 0644
    const mode_t mode = (stat(tv.path, &ost) == 0) ? (ost.st_mode & 07777) : 0644;

    // Created with mode 0600; the mode above is applied once the text is written
    const int tfd = mkstemp(tmp);
    if (tfd < 0) {
        vtree_log("[viewer] save FAILED (mkstemp): %s (errno %d: %s)\n", tv.path, errno, strerror(errno));
        return false;
    }
    FILE *f = fdopen(tfd, "wb");
    if (!f) {
        vtree_log("[viewer] save FAILED (fdopen): %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        close(tfd);
        unlink(tmp);
        return false;
    }
    for (int i = 0; i < tv.tl.count; i++) {
        fwrite(text_lines_get(&tv.tl, i), 1, text_lines_len(&tv.tl, i), f);   // (ferror is checked below)
        if (i < tv.tl.count - 1) fputs(tv.tl.line[i].crlf ? "\r\n" : "\n", f);
    }
    bool ok = (fflush(f) == 0) && (ferror(f) == 0);
    // After the last write (which would clear set-id bits) and before the fsync that
    // covers it.  Failure is ignored: FAT/exFAT may refuse to change a mode.
    if (ok) (void)fchmod(fileno(f), mode);
    ok = ok && (fsync(fileno(f)) == 0);
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        vtree_log("[viewer] save FAILED (write): %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        unlink(tmp);
        return false;
    }
    if (rename(tmp, tv.path) != 0) {
        vtree_log("[viewer] save FAILED (rename): %s -> %s (errno %d: %s)\n",
                  tmp, tv.path, errno, strerror(errno));
        unlink(tmp);
        return false;
    }
    vtree_log("[viewer] saved: %s  (%d lines)\n", tv.path, tv.tl.count);
    return true;
}

// Save and, if that fails, say so.  The buffer is kept either way.
static bool tv_save_or_report(AppContext *ctx) {
    bool ok = tv_save();
    if (ok) tv.modified = false;
    else    dialogs_message_open(ctx, tr("Error_SaveTitle"), tr("Error_SaveFailed"));
    return ok;
}

// The next n bytes of f are exactly those at s
static bool tv_next_is(FILE *f, const char *s, size_t n) {
    char got[4096];
    while (n > 0) {
        const size_t part = n < sizeof(got) ? n : sizeof(got);
        if (fread(got, 1, part, f) != part || memcmp(got, s, part) != 0) return false;
        s += part;
        n -= part;
    }
    return true;
}

// Whether closing now would lose something: tv_save() would write other bytes
// than the file holds.  tv.modified alone does not say so (a line confirmed
// unchanged, or added and deleted again).  A file that cannot be read back
// counts as different.
static bool tv_has_unsaved(void) {
    if (!tv.modified || tv.read_only) return false;
    struct stat st;
    if (stat(tv.path, &st) != 0 || !S_ISREG(st.st_mode)) return true;
    if (st.st_size != (off_t)text_lines_bytes(&tv.tl)) return true;
    FILE *f = fopen(tv.path, "rb");
    if (!f) return true;
    bool same = true;
    for (int i = 0; i < tv.tl.count && same; i++) {
        same = tv_next_is(f, text_lines_get(&tv.tl, i), text_lines_len(&tv.tl, i));
        if (same && i < tv.tl.count - 1) {
            const bool crlf = tv.tl.line[i].crlf;
            same = tv_next_is(f, crlf ? "\r\n" : "\n", crlf ? 2 : 1);
        }
    }
    same = same && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return !same;
}

// Outcome of gathering the text to be formatted
typedef enum { TV_TEXT_OK, TV_TEXT_READ_FAILED, TV_TEXT_TOO_LARGE, TV_TEXT_NO_MEMORY } TvText;

// The buffer's text as tv_save() would write it.  On TV_TEXT_OK the caller
// frees *out.  Edits can take it past TV_MAX_BYTES, which is refused.
static TvText tv_buffer_text(char **out, size_t *out_len) {
    if (text_lines_bytes(&tv.tl) > TV_MAX_BYTES) return TV_TEXT_TOO_LARGE;
    char *text = text_lines_join(&tv.tl, out_len);
    if (!text) return TV_TEXT_NO_MEMORY;
    *out = text;
    return TV_TEXT_OK;
}

// The whole of the file on disk, regular files only.  On TV_TEXT_OK the caller
// frees *out.  One byte more than the cap is asked for, so that a file over it
// (also one that grew, or reports no size) is noticed.
static TvText tv_file_text(char **out, size_t *out_len) {
    struct stat st;
    if (stat(tv.path, &st) != 0) return TV_TEXT_READ_FAILED;
    if (!S_ISREG(st.st_mode)) { errno = EINVAL; return TV_TEXT_READ_FAILED; }
    FILE *f = fopen(tv.path, "rb");
    if (!f) return TV_TEXT_READ_FAILED;
    char *text = malloc((size_t)TV_MAX_BYTES + 1);
    if (!text) { fclose(f); return TV_TEXT_NO_MEMORY; }
    size_t got = fread(text, 1, (size_t)TV_MAX_BYTES + 1, f);
    bool failed = (ferror(f) != 0);
    fclose(f);
    if (failed || got > TV_MAX_BYTES) {
        free(text);
        return failed ? TV_TEXT_READ_FAILED : TV_TEXT_TOO_LARGE;
    }
    *out     = text;
    *out_len = got;
    return TV_TEXT_OK;
}

// Re-indent the JSON and put the result in the buffer.  A failure changes
// neither the text, the modified flag nor the search; invalid JSON only moves
// the cursor to the line with the error.
static void tv_op_format(AppContext *ctx) {
    char         *src = NULL;
    size_t        src_len = 0;
    JsonFmtResult res = {0};

    // An exact buffer includes unsaved edits; otherwise it holds only part of
    // the file (or a cut form of it), so the file is read again
    TvText got = tv.exact ? tv_buffer_text(&src, &src_len) : tv_file_text(&src, &src_len);
    JsonFmtStatus status = JSON_FMT_OK;
    if (got == TV_TEXT_OK) {
        // The size cap is the only limit of the viewer
        const JsonFmtLimits lim = { .max_bytes = TV_MAX_BYTES, .max_lines = TV_MAX_BYTES + 1,
                                    .max_line_len = TV_MAX_BYTES };
        status = json_format(src, src_len, &lim, &res);
    }

    if (got == TV_TEXT_NO_MEMORY || status == JSON_FMT_NO_MEMORY) {
        vtree_log("[viewer] format FAILED (out of memory): %s\n", tv.path);
        dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
        goto done;
    }
    if (got == TV_TEXT_READ_FAILED) {
        vtree_log("[viewer] format FAILED (read): %s (errno %d: %s)\n", tv.path, errno, strerror(errno));
        dialogs_message_open(ctx, tr("Error_FormatTitle"), tr("Error_FormatRead"));
        goto done;
    }
    if (got == TV_TEXT_TOO_LARGE || status == JSON_FMT_LIMIT) {
        vtree_log("[viewer] format FAILED (over a viewer limit): %s\n", tv.path);
        dialogs_message_open(ctx, tr("Error_FormatTitle"), tr("Error_FormatTooLarge"));
        goto done;
    }
    if (status == JSON_FMT_INVALID) {
        vtree_log("[viewer] format FAILED (invalid, line %d column %d: %s): %s\n",
                  res.err_line, res.err_col, res.err_reason, tv.path);
        if (res.err_line <= tv.tl.count) {
            tv.cur_line = res.err_line - 1;
            tv.x_off    = 0;
            tv_clamp_scroll(ctx);
            tv_sync_search_idx();
        }
        char msg[DIALOGS_MESSAGE_MAX];
        snprintf(msg, sizeof(msg), tr("Error_FormatInvalid"), res.err_line, res.err_col);
        dialogs_message_open(ctx, tr("Error_FormatTitle"), msg);
        goto done;
    }

    if (tv.exact && res.len == src_len && memcmp(res.text, src, src_len) == 0) {
        tv_notice_key = "Viewer_AlreadyFormatted";
        goto done;
    }
    // The result becomes the buffer's storage, without its spare room
    char *fit = realloc(res.text, res.len + 1);
    if (fit) res.text = fit;
    if (!text_lines_load(&tv.tl, res.text, res.len, res.len + 1)) {
        vtree_log("[viewer] format FAILED (out of memory): %s\n", tv.path);
        dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
        goto done;
    }
    res.text = NULL;                        // now owned by tv.tl
    if (!tv.exact) {
        tv.truncated = false;
        tv.exact     = true;
        tv.read_only = (access(tv.path, W_OK) != 0);
    }
    tv.modified = !tv.read_only;
    tv_clear_search();
    tv.cur_line = 0;
    tv.top_line = 0;
    tv.x_off    = 0;
    vtree_log("[viewer] formatted: %s  (%d lines)%s\n",
              tv.path, tv.tl.count, tv.read_only ? "  [view only]" : "");

done:
    free(src);
    free(res.text);
}

// Close the viewer and return to the explorer: every way out goes through here
static void tv_leave(AppContext *ctx) {
    viewer_close(ctx);
    ctx->explorer.current_mode = MODE_EXPLORER;
}

// The answer to the "save before closing?" prompt
static void tv_answer_unsaved(AppContext *ctx, SDL_GameControllerButton btn) {
    switch (dialogs_unsaved_handle_button(ctx, btn)) {
    case DIALOGS_UNSAVED_SAVE:
        if (tv_save_or_report(ctx)) tv_leave(ctx);
        break;
    case DIALOGS_UNSAVED_DISCARD:
        tv_leave(ctx);
        break;
    case DIALOGS_UNSAVED_CANCEL:
    case DIALOGS_UNSAVED_WAIT:
        break;
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

// No memory to hold the file: say so and stay in the explorer
static void tv_open_no_memory(AppContext *ctx) {
    vtree_log("[viewer] open FAILED (out of memory): %s\n", tv.path);
    tv_leave(ctx);
    dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
}

// The buffer for a file that cannot be opened: a view-only line saying so
static bool tv_load_placeholder(void) {
    static const char text[] = "[could not open file]";
    char *buf = malloc(sizeof(text));
    if (!buf) return false;
    memcpy(buf, text, sizeof(text));
    if (text_lines_load(&tv.tl, buf, sizeof(text) - 1, sizeof(text))) return true;
    free(buf);
    return false;
}

void viewer_open(AppContext *ctx, const char *path) {
    viewer_close(ctx);
    copy_str(tv.path, path, sizeof(tv.path));

    // Read the file
    FILE *f = fopen(path, "rb");
    if (!f) {
        vtree_log("[viewer] open FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        if (!tv_load_placeholder()) { tv_open_no_memory(ctx); return; }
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
    char *buf = malloc((size_t)fsz + 1);
    if (!buf) { fclose(f); tv_open_no_memory(ctx); return; }
    size_t got = fread(buf, 1, (size_t)fsz, f);
    bool short_read = (got < (size_t)fsz) || ferror(f);
    // Size said "fsz bytes" but more data follows (size unknown or file grew,
    // e.g. /proc files report 0): not fully loaded either.
    if (!short_read && !byte_capped && fgetc(f) != EOF) short_read = true;
    fclose(f);

    // Embedded NUL: the text would be cut at the NUL on display and save, so the
    // file must not be saved from this buffer.
    bool has_nul = (memchr(buf, '\0', got) != NULL);

    if (!text_lines_load(&tv.tl, buf, got, (size_t)fsz + 1)) {
        free(buf);
        tv_open_no_memory(ctx);
        return;
    }
    tv.truncated = byte_capped || short_read;

    // A file that didn't load exactly is view-only — saving would change or drop data.
    tv.read_only = tv.truncated || has_nul || (access(path, W_OK) != 0);
    tv.exact     = !tv.truncated && !has_nul;

    vtree_log("[viewer] opened: %s  size=%lld bytes  lines=%d%s\n",
              path, (long long)fsz, tv.tl.count, tv.read_only ? "  [read-only]" : "");

    ctx->explorer.current_mode = MODE_VIEW_TEXT;
}

// Forget everything but the text: a pending keyboard, the menu and the search
static void tv_reset_input(void) {
    tv_osk_pending = false;
    tv_osk_line    = -1;
    tv_menu_open   = false;
    tv_confirm_del = false;
    tv_clear_search();
    tv_search_osk_pending = false;
}

void viewer_close(AppContext *ctx) {
    (void)ctx;
    tv_reset_input();
    tv_notice_key = NULL;
    text_lines_free(&tv.tl);
    const TextLines empty = tv.tl;   // (keeps the generation, which is never reset)
    memset(&tv, 0, sizeof(tv));
    tv.tl = empty;
}

// The keyboard was cancelled: the text and any unsaved changes stay
void viewer_osk_cancel(AppContext *ctx) {
    tv_reset_input();
    ctx->explorer.current_mode = MODE_VIEW_TEXT;
}

// Called by osk_confirm() (keyboard.c) with the edited line.
void viewer_osk_commit(AppContext *ctx, const char *new_text) {
    ctx->explorer.current_mode = MODE_VIEW_TEXT;
    // A line confirmed as it was is not a change
    if (tv_osk_line >= 0 && tv_osk_line < tv.tl.count
        && strcmp(text_lines_get(&tv.tl, tv_osk_line), new_text) != 0) {
        // (the room was reserved when the keyboard opened)
        if (text_lines_set(&tv.tl, tv_osk_line, new_text, strlen(new_text))) {
            vtree_log("[viewer] line %d edited\n", tv_osk_line + 1);
            tv.modified = true;
            tv_clear_search();
        } else {
            vtree_log("[viewer] edit FAILED (out of memory): %s\n", tv.path);
            dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
        }
    }
    tv_osk_pending = false;
    tv_osk_line    = -1;
}

bool viewer_osk_is_pending(void) { return tv_osk_pending; }
int  viewer_osk_line_index(void) { return tv_osk_line; }

// Read-only accessor for a line's text — used by main.c to seed the OSK.  Valid
// only until the text is next changed.
const char *viewer_get_line(int idx) {
    return text_lines_get(&tv.tl, idx);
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
        tv_clear_search();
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
    for (int i = 0; i < tv.tl.count; i++) {
        const char *p = text_lines_get(&tv.tl, i);
        bool found = false;
        while (*p && !found) {
            if (cmp(p, tv_search_query, qlen) == 0) found = true;
            else p++;
        }
        tv.tl.line[i].match = found;
        if (found) tv_search_count++;
    }

    if (tv_search_count == 0) {
        tv_search_idx      = -1;
        tv_search_no_match = true;
        ctx->explorer.current_mode       = MODE_VIEW_TEXT;
        return;
    }

    tv_search_no_match = false;
    // The same query again: the next match after the cursor line (wrapping).
    // A new one: the first match at or after it, else the first of the file.
    int at = tv_find_match(same_query ? tv.cur_line + 1 : tv.cur_line, 1);
    if (!same_query && at < tv.cur_line) at = tv_find_match(0, 1);
    tv.cur_line = at;
    tv_sync_search_idx();
    tv_clamp_scroll(ctx);
    ctx->explorer.current_mode = MODE_VIEW_TEXT;
}

// Move the cursor to the next (dir 1) or previous (-1) match
static void tv_step_match(AppContext *ctx, int dir) {
    const int at = tv_find_match(tv.cur_line + dir, dir);
    if (at < 0) return;
    tv.cur_line = at;
    tv_sync_search_idx();
    tv_clamp_scroll(ctx);
}

// ---------------------------------------------------------------------------
// Line operations
// ---------------------------------------------------------------------------

// Whether the text can grow by add bytes without passing TV_MAX_BYTES; if not,
// say so in the footer
static bool tv_has_room(size_t add) {
    const size_t bytes = text_lines_bytes(&tv.tl);
    if (bytes <= TV_MAX_BYTES && add <= TV_MAX_BYTES - bytes) return true;
    tv_notice_key = "Viewer_FileFull";
    return false;
}

static void tv_report_no_memory(AppContext *ctx, const char *what) {
    vtree_log("[viewer] %s FAILED (out of memory): %s\n", what, tv.path);
    dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
}

// A line was added after the cursor line: move to it
static void tv_line_added(AppContext *ctx) {
    tv.cur_line++;
    tv.modified = true;
    tv_clear_search();
    tv_clamp_scroll(ctx);
}

static void tv_op_new_line(AppContext *ctx) {
    if (!tv_has_room(tv.tl.line[tv.cur_line].crlf ? 2 : 1)) return;
    if (!text_lines_insert_empty(&tv.tl, tv.cur_line + 1)) { tv_report_no_memory(ctx, "new line"); return; }
    tv_line_added(ctx);
}

static void tv_op_duplicate_line(AppContext *ctx) {
    if (!tv_has_room(text_lines_len(&tv.tl, tv.cur_line) + (tv.tl.line[tv.cur_line].crlf ? 2 : 1))) return;
    if (!text_lines_duplicate(&tv.tl, tv.cur_line)) { tv_report_no_memory(ctx, "duplicate line"); return; }
    tv_line_added(ctx);
}

static void tv_op_delete_line(AppContext *ctx) {
    // Deleting the only line when it is empty leaves the buffer as it was
    if (tv.tl.count == 1 && text_lines_len(&tv.tl, 0) == 0) return;
    text_lines_delete(&tv.tl, tv.cur_line);
    if (tv.cur_line >= tv.tl.count) tv.cur_line = tv.tl.count - 1;
    tv.modified = true;
    tv_clear_search();
    tv_clamp_scroll(ctx);
}

// ---------------------------------------------------------------------------
// Menu overlay draw (called from viewer_draw when tv_menu_open)
// ---------------------------------------------------------------------------

static const char *const tv_menu_labels[TV_ITEM_COUNT] = {
    [TV_ITEM_NEW]       = "Viewer_MenuNewLine",
    [TV_ITEM_DUPLICATE] = "Viewer_MenuDuplicate",
    [TV_ITEM_DELETE]    = "Viewer_MenuDelete",
    [TV_ITEM_SEARCH]    = "Viewer_MenuSearch",
    [TV_ITEM_FORMAT]    = "Viewer_MenuFormat",
};

// The items of the menu for the open file, in order; returns how many.  The one
// list for both drawing and input.
static int tv_menu_items(TvMenuItem items[TV_ITEM_COUNT]) {
    int n = 0;
    if (!tv.read_only) {
        items[n++] = TV_ITEM_NEW;
        items[n++] = TV_ITEM_DUPLICATE;
        items[n++] = TV_ITEM_DELETE;
    }
    items[n++] = TV_ITEM_SEARCH;
    if (tv_can_format()) items[n++] = TV_ITEM_FORMAT;
    return n;
}

static void tv_draw_menu(AppContext *ctx) {
    // The line menu as a Flat list modal, like the explorer's menu: the title, the item rows and,
    // while a delete awaits its confirmation, the confirmation in the hint band (in the warning
    // colour, with the Delete row in it too)
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    TvMenuItem items[TV_ITEM_COUNT];
    const int count = tv_menu_items(items);
    const bool has_delete = !tv.read_only;
    FlatRow rows[TV_ITEM_COUNT];
    const char *title = tr("Viewer_MenuTitle");
    int content = 0;
    if (ctx->render.font_header) { char o[TEXT_FIT_OUT_LEN]; content = ui_fit_text(ctx, ctx->render.font_header, title, UI_DIM_MAX, false, o); }
    for (int i = 0; i < count; i++) {
        rows[i] = (FlatRow){ NULL, tr(tv_menu_labels[items[i]]), false, false,
                             tv_confirm_del && items[i] == TV_ITEM_DELETE, false };
        if (ctx->render.font_menu) {
            char o[TEXT_FIT_OUT_LEN];
            content = SDL_max(content, ui_fit_text(ctx, ctx->render.font_menu, rows[i].label, UI_DIM_MAX, false, o));
        }
    }
    // The confirmation's width counts towards the content whether or not a delete is pending, so the
    // box does not change width when the confirmation starts or ends, and the hint is not clipped
    // (Confirm and Back, as the handler reads them; Menu also cancels, but is not shown.  Everything is
    // protected: a confirmation is never cut or partly dropped)
    const HintSpec del_hs = { tr("Hint_Txt_DeleteConfirm"), NULL, { 0, false, true }, true };
    if (has_delete) content = SDL_max(content, ui_hint_width(ctx, &del_hs));
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 300), .content_w = content,
                                 // (the hint band is there only while a delete awaits confirmation, so there is no
                                 // empty band under the rows; the confirmation is never dropped for lack of room)
                                 .has_title = true, .has_hint = tv_confirm_del, .protect_hint = tv_confirm_del,
                                 .rows = count, .sel = tv_menu_sel };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_list_rows(ctx, &mod, rows, count, tv_menu_sel);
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

    tv_notice_key = NULL;   // any button press dismisses the notice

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
        TvMenuItem items[TV_ITEM_COUNT];
        const int count = tv_menu_items(items);
        if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
            tv_menu_open = false;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
            tv_menu_sel = (tv_menu_sel - 1 + count) % count;
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
            tv_menu_sel = (tv_menu_sel + 1) % count;
        } else if (btn == ctx->config.cfg.k_confirm) {
            switch (items[tv_menu_sel]) {
            case TV_ITEM_NEW:
                tv_op_new_line(ctx);
                tv_menu_open = false;
                break;
            case TV_ITEM_DUPLICATE:
                tv_op_duplicate_line(ctx);
                tv_menu_open = false;
                break;
            case TV_ITEM_DELETE:
                if (text_lines_len(&tv.tl, tv.cur_line) == 0) {
                    tv_op_delete_line(ctx);    // empty line — delete immediately
                    tv_menu_open = false;
                } else {
                    tv_confirm_del = true;  // non-empty — ask first
                }
                break;
            case TV_ITEM_SEARCH:
                tv_search_osk_pending = true;
                tv_search_no_match    = false;
                tv_menu_open          = false;
                break;
            case TV_ITEM_FORMAT:
                tv_menu_open = false;
                tv_op_format(ctx);
                break;
            case TV_ITEM_COUNT:
                break;
            }
        }
        return;
    }

    if (btn == ctx->config.cfg.k_back) {
        if (tv_has_unsaved()) dialogs_unsaved_open(ctx);
        else                  tv_leave(ctx);
        return;
    }

    // A view-only file has only Search to offer, unless it can be formatted
    if (btn == ctx->config.cfg.k_menu && tv.read_only && !tv_can_format()) {
        tv_search_osk_pending = true;
        tv_search_no_match    = false;
        return;
    }

    if (btn == ctx->config.cfg.k_menu) {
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
        const size_t osk_max = sizeof(ctx->input.osk.buf) - 1;
        const size_t len = text_lines_len(&tv.tl, tv.cur_line);
        if (len > osk_max) {
            tv_notice_key = "Viewer_LineTooLong";
            return;
        }
        // Refuse now rather than lose the typing on confirm: room in the file for
        // the longest line the keyboard can give, and memory for it
        if (!tv_has_room(osk_max - len)) return;
        if (!text_lines_reserve(&tv.tl, sizeof(ctx->input.osk.buf))) {
            tv_report_no_memory(ctx, "edit");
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
        if (tv.cur_line >= tv.tl.count) tv.cur_line = tv.tl.count - 1;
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
        tv.top_line = SDL_min(SDL_max(0, tv.tl.count - vis), tv.top_line + vis);
        tv.cur_line = tv.top_line;
        tv_clamp_scroll(ctx);
        tv_sync_search_idx();
    }
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
        if (tv_search_count > 0) {
            tv_step_match(ctx, -1);
        } else {
            int step = (ctx->render.font_list ? TTF_FontHeight(ctx->render.font_list) : ctx->render.ui.font_px[UI_FONT_LIST]) * 4;
            tv.x_off = SDL_max(0, tv.x_off - step);
        }
    }
    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
        if (tv_search_count > 0) {
            tv_step_match(ctx, 1);
        } else {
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

// A long line is never expanded or measured as a whole: its expanded form is
// built in a window, and the part left of the screen is skipped in chunks
#define TV_WIN_BYTES    2048
#define TV_CHUNK_COLS   128
#define TV_SLICES       64

// What was last drawn of a line, so that an unchanged line is not measured again
// on every frame.  (pos, x) is the chunk drawing started in: its source offset and
// the pixel width of everything before it, from which a further pan resumes.
typedef struct {
    bool     valid;
    int      line;
    unsigned text_gen, font_gen;
    size_t   pos;
    int      x;
    int      x_off, clip_w, view_w;   // what the three fields below were worked out for
    size_t   from, to;                // the span drawn, in the window expanded from pos;
    int      dx;                      // empty (from == to) if nothing shows.  dx: from text_x
} TvSlice;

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

// draw_txt() for line[from..to), restoring line[to] afterwards.
static void tv_draw_span(TTF_Font *f, char *line, size_t from, size_t to,
                         int x, int y, SDL_Color col) {
    char saved = line[to];
    line[to] = '\0';
    draw_txt(f, line + from, x, y, col);
    line[to] = saved;
}

// Work out which part of the line shows and where, into s (whose key fields the
// caller has set).  win (TV_WIN_BYTES) is left holding the expansion from s->pos.
// resume: s->pos and s->x are still right for this text and font.
static void tv_slice_line(TTF_Font *f, const char *line, size_t len, TvSlice *s,
                          bool resume, char *win) {
    s->from = s->to = 0;
    s->dx = 0;

    // Tabs are shown as spaces: work on an expanded copy, whose tab stops are
    // counted from the start of the line however far it is panned
    size_t n = expand_tabs(win, TV_WIN_BYTES, line, len);

    // The whole line is in the window (a cut one fills it to within a character)
    // and no wider than the screen: draw it whole
    if (n < TV_WIN_BYTES - 8 && !tv_first_over(f, win, 0, n, s->view_w)) {
        s->pos = 0;
        s->x   = 0;
        s->to  = n;
        s->dx  = -s->x_off;
        return;
    }

    // Extend the slice this far beyond both edges, so that glyphs and combining
    // marks overhanging into view from just outside it are still drawn
    const int margin = TTF_FontHeight(f);
    const int target = SDL_max(0, s->x_off - margin);

    // Find the chunk that reaches past `target`, resuming from the cached one if
    // that is not already beyond it
    size_t pos = 0;
    int    x   = 0;
    if (resume && s->x <= target) {
        pos = s->pos;
        x   = s->x;
    }
    bool visible = false;
    for (;;) {
        const size_t end = tab_chunk_end(line, pos, len, TV_CHUNK_COLS);
        n = expand_tabs(win, TV_WIN_BYTES, line + pos, end - pos);
        const int w = tv_span_w(f, win, 0, n);
        if (x + w > target) { visible = true; break; }
        if (end >= len) break;          // panned past the end
        pos = end;
        x  += w;
    }
    s->pos = pos;
    s->x   = x;
    if (!visible) return;

    n = expand_tabs(win, TV_WIN_BYTES, line + pos, len - pos);

    // First code point reaching into the left margin
    const size_t over = tv_first_over(f, win, 0, n, target - x);
    if (!over) return;
    size_t first = 0;
    for (size_t i = 0; i < over; i = utf8_next(win, i, n)) first = i;

    // Width of the skipped prefix, taken as the difference of two spans ending in
    // the same glyph so that kerning at the cut and glyph overhang are allowed for
    int skip = 0;
    if (first > 0) {
        const size_t m = utf8_next(win, first, n);
        skip = tv_span_w(f, win, 0, m) - tv_span_w(f, win, first, m);
    }

    size_t end = tv_first_over(f, win, first, n, s->x_off - x - skip + s->clip_w + margin);
    if (!end) end = n;

    s->from = first;
    s->to   = end;
    s->dx   = x + skip - s->x_off;
}

// Draw line li panned by tv.x_off; the caller has set the clip rect.
static void tv_draw_line(AppContext *ctx, int li, int text_x, int y,
                         int clip_w, SDL_Color col) {
    // Static cache: a line is measured only when it, the pan, the width or the
    // fonts change, and a long one is not walked from its start every time
    static TvSlice slices[TV_SLICES];

    TTF_Font   *f    = ctx->render.font_list;
    const char *line = text_lines_get(&tv.tl, li);
    const size_t len = text_lines_len(&tv.tl, li);
    if (!f || !len) return;

    TvSlice *s = &slices[li % TV_SLICES];
    const unsigned font_gen = fonts_main_generation();
    const bool same = s->valid && s->line == li && s->text_gen == tv.tl.gen && s->font_gen == font_gen;
    char win[TV_WIN_BYTES];
    if (same && s->x_off == tv.x_off && s->clip_w == clip_w && s->view_w == ctx->render.view_w) {
        if (s->from == s->to) return;
        expand_tabs(win, sizeof(win), line + s->pos, len - s->pos);
    } else {
        s->valid    = true;
        s->line     = li;
        s->text_gen = tv.tl.gen;
        s->font_gen = font_gen;
        s->x_off    = tv.x_off;
        s->clip_w   = clip_w;
        s->view_w   = ctx->render.view_w;
        tv_slice_line(f, line, len, s, same, win);
        if (s->from == s->to) return;
    }

    tv_draw_span(f, win, s->from, s->to, text_x + s->dx, y, col);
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
    char pos[32]; snprintf(pos, sizeof(pos), "L%d/%d", tv.cur_line + 1, tv.tl.count);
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
        for (int n = tv.tl.count; n >= 10000; n /= 10) digits++;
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
        if (li >= tv.tl.count) break;
        int ry = head_h + i * item_h;

        // (no alternating row tint: the Flat look has none)
        // Search match tint (drawn before cursor highlight so cursor wins)
        if (tv_search_count > 0 && li != tv.cur_line && tv.tl.line[li].match) {
            SDL_SetRenderDrawBlendMode(ctx->render.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ctx->render.renderer,
                ctx->config.cfg.theme.marked.r, ctx->config.cfg.theme.marked.g, ctx->config.cfg.theme.marked.b, 60);
            SDL_Rect sr = {0, ry, ctx->render.view_w, item_h};
            SDL_RenderFillRect(ctx->render.renderer, &sr);
            SDL_SetRenderDrawBlendMode(ctx->render.renderer, SDL_BLENDMODE_NONE);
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
        tv_draw_line(ctx, li, text_x, ry + len2, clip.w, tc);
        SDL_RenderSetClipRect(ctx->render.renderer, NULL);
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    // Hint markup (hint_markup.h).  Start saves only a modified, writable file, and is never dropped then.  With no
    // matches shown the Menu button (Search in a read-only file, the line menu otherwise) is never dropped; while
    // matches are shown the case toggle X is kept instead (Menu is not in those lines).  Confirm (edit line) and Back
    // (close) are not shown.  Match stepping is the D-pad's left and right
    const bool can_save = tv.modified && !tv.read_only;
    const char *hint_key = tv_search_count > 0 ? (can_save ? "Hint_Txt_SearchModified" : "Hint_Txt_Search")
                         : (tv.read_only && !tv_can_format()) ? "Hint_Txt_ReadOnly"
                         : can_save            ? "Hint_Txt_Modified" : "Hint_Txt_Edit";
    HintSpec hint_spec = { tr(hint_key), NULL, { 0, false, false }, false };
    hint_spec.prot.protect_keys = tv_search_count > 0 ? (can_save ? HINT_PROT_TXT_SEARCH_SAVE : HINT_PROT_TXT_SEARCH)
                                                      : (can_save ? HINT_PROT_TXT_BROWSE_SAVE : HINT_PROT_TXT_BROWSE);
    // Search status + case indicator — right-aligned in footer (always shown); the hint
    // keeps clear of it, losing whole segments if need be (see ui_draw_footer_hints)
    {
        const char *case_lbl = tv_search_case ? "Aa" : "aa";
        char srch[80];
        if (tv_notice_key)
            snprintf(srch, sizeof(srch), "%s · %s", tr(tv_notice_key), case_lbl);
        else if (tv_search_no_match)
            snprintf(srch, sizeof(srch), "%s · %s", tr("Viewer_SearchNotFound"), case_lbl);
        else if (tv_search_count > 0) {
            char cnt[32];
            snprintf(cnt, sizeof(cnt), tr("Viewer_SearchResult"), tv_search_idx + 1, tv_search_count);
            snprintf(srch, sizeof(srch), "%s · %s", cnt, case_lbl);
        } else {
            snprintf(srch, sizeof(srch), "%s", case_lbl);
        }
        SDL_Color sc = tv_notice_key           ? P->bar_marked :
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