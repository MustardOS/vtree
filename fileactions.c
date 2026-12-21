// fileactions.c — the file changes chosen from the menus
#include "fileactions.h"
#include "dialogs.h"
#include "explorer.h"
#include "fileop.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void reload_panes(AppContext *ctx) {
    load_dir(ctx, 0, ctx->explorer.panes[0].current_path);
    load_dir(ctx, 1, ctx->explorer.panes[1].current_path);
}

// Where path is, or belongs, in the clipboard's sorted paths
static int path_slot(const Clipboard *clip, const char *path) {
    int lo = 0, hi = clip->count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(clip->by_path[mid], path) < 0) lo = mid + 1;
        else                                      hi = mid;
    }
    return lo;
}

// Room for one more entry.  On failure the clipboard is still as it was.
static bool clipboard_grow(Clipboard *clip) {
    if (clip->count < clip->capacity) return true;
    if (clip->capacity > INT_MAX / 2) return false;
    int cap = clip->capacity > 0 ? clip->capacity * 2 : 64;

    ClipItem *items = realloc(clip->items, (size_t)cap * sizeof(*items));
    if (!items) return false;
    clip->items = items;
    const char **by_path = realloc(clip->by_path, (size_t)cap * sizeof(*by_path));
    if (!by_path) return false;
    clip->by_path  = by_path;
    clip->capacity = cap;
    return true;
}

bool fileactions_clipboard_add(AppContext *ctx, const char *src_path, const char *name) {
    Clipboard *clip = &ctx->clipboard.clip;
    if (!clipboard_grow(clip)) return false;

    size_t path_size = strlen(src_path) + 1, name_size = strlen(name) + 1;
    char *text = malloc(path_size + name_size);
    if (!text) return false;
    memcpy(text, src_path, path_size);
    memcpy(text + path_size, name, name_size);

    int at = path_slot(clip, text);
    memmove(&clip->by_path[at + 1], &clip->by_path[at],
            (size_t)(clip->count - at) * sizeof(*clip->by_path));
    clip->by_path[at] = text;
    clip->items[clip->count].src_path = text;
    clip->items[clip->count].name     = text + path_size;
    clip->count++;
    return true;
}

bool fileactions_clipboard_contains(const AppContext *ctx, const char *path) {
    const Clipboard *clip = &ctx->clipboard.clip;
    int at = path_slot(clip, path);
    return at < clip->count && strcmp(clip->by_path[at], path) == 0;
}

void fileactions_clipboard_clear(AppContext *ctx) {
    Clipboard *clip = &ctx->clipboard.clip;
    for (int i = 0; i < clip->count; i++) free(clip->items[i].src_path);
    free(clip->items);
    free(clip->by_path);
    memset(clip, 0, sizeof(*clip));   // OP_NONE is 0
}

// Append the entry name of the folder dir
static bool add_entry(AppContext *ctx, const char *dir, const char *name) {
    char path[MAX_PATH];
    join_path(path, dir, name);
    return fileactions_clipboard_add(ctx, path, name);
}

FileactionsClip fileactions_clipboard_take(AppContext *ctx, FileOp op) {
    Clipboard *clip = &ctx->clipboard.clip;
    if (clip->op != OP_NONE) {
        if (clip->op == op) {
            fileactions_clipboard_clear(ctx);
            return FILEACTIONS_CLIP_CLEARED;
        }
        clip->op = op;
        return FILEACTIONS_CLIP_SWITCHED;
    }
    fileactions_clipboard_clear(ctx);
    int first, end;
    explorer_visible_panes(ctx, &first, &end);
    bool ok = true;
    for (int p = first; p < end && ok; p++) {
        const AppState *ps = &ctx->explorer.panes[p];
        for (int i = 0; i < ps->file_count && ok; i++)
            if (ps->files[i].marked) ok = add_entry(ctx, ps->current_path, ps->files[i].name);
    }
    const AppState *s = &ctx->explorer.panes[ctx->explorer.active_pane];
    bool nothing_shown = (clip->count == 0 && s->file_count == 0);
    if (ok && clip->count == 0 && s->file_count > 0 && strcmp(s->files[s->selected_index].name, "..") != 0)
        ok = add_entry(ctx, s->current_path, s->files[s->selected_index].name);

    if (!ok) {
        // All or nothing: a part of the selection must not pass for the whole
        fileactions_clipboard_clear(ctx);
        return FILEACTIONS_CLIP_NO_MEMORY;
    }
    for (int p = first; p < end; p++) {
        AppState *ps = &ctx->explorer.panes[p];
        for (int i = 0; i < ps->file_count; i++) ps->files[i].marked = false;
    }
    if (!nothing_shown) clip->op = op;   // otherwise leave the clipboard empty
    return FILEACTIONS_CLIP_TAKEN;
}

// Delete the entry name of the folder dir; true if that failed, in whole or part
static bool delete_failed(const char *dir, const char *name) {
    char path[MAX_PATH];
    join_path(path, dir, name);
    if (delete_path(path) == 0) return false;
    // Already gone (marked in both panes, or inside a folder deleted before it)
    // is no failure.  A path that may have been cut short proves nothing.
    struct stat st;
    return !(strlen(path) < MAX_PATH - 1 && lstat(path, &st) != 0 && errno == ENOENT);
}

void fileactions_delete(AppContext *ctx) {
    // Delete marked files from the panes shown; fall back to active pane cursor
    int deleted = 0, failed = 0;
    int first, end;
    explorer_visible_panes(ctx, &first, &end);
    for (int p = first; p < end; p++) {
        const AppState *ps = &ctx->explorer.panes[p];
        for (int i = 0; i < ps->file_count; i++) {
            if (ps->files[i].marked) {
                if (delete_failed(ps->current_path, ps->files[i].name)) failed++;
                deleted++;
            }
        }
    }
    const AppState *s = &ctx->explorer.panes[ctx->explorer.active_pane];
    if (deleted == 0 && s->file_count == 0) return;   // nothing to delete
    if (deleted == 0 && strcmp(s->files[s->selected_index].name, "..") != 0) {
        if (delete_failed(s->current_path, s->files[s->selected_index].name)) failed++;
        deleted++;
    }
    reload_panes(ctx);
    if (failed > 0) dialogs_failures_open(ctx, failed, deleted);
}

void fileactions_symlink(AppContext *ctx, int pane_idx) {
    const Clipboard *clip = &ctx->clipboard.clip;
    const AppState *s = &ctx->explorer.panes[pane_idx];
    int failed = 0, total = clip->count;
    for (int i = 0; i < clip->count; i++) {
        char dst[MAX_PATH];
        join_path(dst, s->current_path, clip->items[i].name);
        if (access(dst, F_OK) == 0) {
            vtree_log("[symlink] skip existing: %s\n", dst);
            continue;
        }
        vtree_log("[symlink] %s -> %s\n", dst, clip->items[i].src_path);
        if (symlink(clip->items[i].src_path, dst) != 0) {
            vtree_log("[symlink] FAILED (errno %d: %s)\n", errno, strerror(errno));
            failed++;
        }
    }
    fileactions_clipboard_clear(ctx);
    reload_panes(ctx);
    if (failed > 0) dialogs_failures_open(ctx, failed, total);
}

// A single path component that names an entry of its own
static bool name_is_valid(const char *name) {
    return name[0] != '\0' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0
        && strchr(name, '/') == NULL;
}

FileactionsName fileactions_rename(AppContext *ctx, const char *dir, const char *old_name, const char *new_name) {
    if (!name_is_valid(new_name)) return FILEACTIONS_NAME_INVALID;
    char old_path[MAX_PATH], new_path[MAX_PATH];
    join_path(old_path, dir, old_name);
    join_path(new_path, dir, new_name);
    if (strcmp(old_path, new_path) == 0) return FILEACTIONS_NAME_OK;

    // rename() replaces whatever is at new_path, so look first (renameat2's
    // RENAME_NOREPLACE cannot be relied on for FAT).  The one thing allowed to
    // be there is the entry itself, which is how FAT and exFAT answer for a
    // change of capitals only.
    struct stat there, own;
    if (lstat(new_path, &there) == 0) {
        if (lstat(old_path, &own) != 0 || own.st_dev != there.st_dev || own.st_ino != there.st_ino) {
            vtree_log("[rename] refused, name exists: %s\n", new_path);
            return FILEACTIONS_NAME_EXISTS;
        }
    } else if (errno != ENOENT) {
        vtree_log("[rename] lstat FAILED: %s (errno %d: %s)\n", new_path, errno, strerror(errno));
        return FILEACTIONS_NAME_FAILED;
    }

    vtree_log("[rename] %s -> %s\n", old_path, new_path);
    FileactionsName result = FILEACTIONS_NAME_OK;
    if (rename(old_path, new_path) != 0) {
        vtree_log("[rename] FAILED (errno %d: %s)\n", errno, strerror(errno));
        result = FILEACTIONS_NAME_FAILED;
    }
    reload_panes(ctx);
    return result;
}

FileactionsName fileactions_new_file(AppContext *ctx, const char *dir, const char *name) {
    if (!name_is_valid(name)) return FILEACTIONS_NAME_INVALID;
    char new_path[MAX_PATH];
    join_path(new_path, dir, name);
    vtree_log("[newfile] %s\n", new_path);
    // O_EXCL: an existing file is never emptied
    int fd = open(new_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0666);
    FileactionsName result = FILEACTIONS_NAME_OK;
    if (fd >= 0) {
        close(fd);
    } else {
        vtree_log("[newfile] FAILED (errno %d: %s)\n", errno, strerror(errno));
        if (errno == EEXIST) return FILEACTIONS_NAME_EXISTS;
        result = FILEACTIONS_NAME_FAILED;
    }
    reload_panes(ctx);
    return result;
}

FileactionsName fileactions_new_dir(AppContext *ctx, const char *dir, const char *name) {
    if (!name_is_valid(name)) return FILEACTIONS_NAME_INVALID;
    char new_path[MAX_PATH];
    join_path(new_path, dir, name);
    vtree_log("[mkdir] %s\n", new_path);
    FileactionsName result = FILEACTIONS_NAME_OK;
    if (mkdir(new_path, 0755) != 0) {
        vtree_log("[mkdir] FAILED (errno %d: %s)\n", errno, strerror(errno));
        if (errno == EEXIST) return FILEACTIONS_NAME_EXISTS;
        result = FILEACTIONS_NAME_FAILED;
    }
    reload_panes(ctx);
    return result;
}
