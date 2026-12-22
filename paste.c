// paste.c — paste (copy/move) modals, background thread and progress overlay
#include "paste.h"
#include "dialogs.h"
#include "fileactions.h"
#include "fileop.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_audio.h"
#include "ui_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>

// ---------------------------------------------------------------------------
// Paste conflict resolution
// ---------------------------------------------------------------------------
typedef enum { PC_OVERWRITE = 0, PC_KEEP_BOTH = 1, PC_SKIP = 2, PC_CANCEL = 3 } PasteConflict;
#define PC_MAX 4
static const char *pc_labels[PC_MAX] = { "Paste_Overwrite", "Paste_KeepBoth", "Paste_Skip", "Paste_Cancel" };

// Why the thread ended without creating anything
typedef enum { REFUSE_NONE, REFUSE_INTO_ITSELF, REFUSE_UNREADABLE, REFUSE_NO_MEMORY } PasteRefusal;

struct PasteState {
    // Modals (main thread only)
    bool conflict_active;
    int  conflict_sel;          // selected option in conflict modal
    int  conflict_count;        // how many clipboard items conflict
    bool dest_active;
    int  dest_sel;              // 0 = left pane, 1 = right pane
    int  dest_pane;             // resolved destination pane index
    bool do_symlink_after_dest; // dest chooser is for symlink, not paste

    // Background paste (copy/move) thread
    pthread_t     tid;
    volatile bool running;      // tid is not yet joined
    volatile bool done;
    PasteConflict res;          // thread arguments, set before it is created
    int           pane_idx;
    int           prog_cur;     // clipboard items completed so far
    int           prog_total;   // total clipboard items
    PasteProgress progress;     // also written by fileop.c
    PasteRefusal  refusal;      // set by the thread, read once it is joined
    int           failed;       // clipboard items with a problem; likewise
};

bool paste_init(AppContext *ctx) {
    ctx->paste = calloc(1, sizeof(*ctx->paste));
    return ctx->paste != NULL;
}

void paste_shutdown(AppContext *ctx) {
    PasteState *st = ctx->paste;
    if (!st) return;
    if (st->running) {
        st->progress.abort_requested = true;
        int err = pthread_join(st->tid, NULL);
        if (err != 0) {
            // The thread may still be using the state: leave it allocated
            vtree_log("[paste] pthread_join FAILED (%d: %s)\n", err, strerror(err));
            return;
        }
        st->running = false;
    }
    free(st);
    ctx->paste = NULL;
}

// True if src already sits at dest: the same path, or the same object reached by
// another path (symlinked folder, second mount point, hard link).
static bool sits_at(const char *src, const char *dest) {
    if (strcmp(src, dest) == 0) return true;
    struct stat a, b;
    return lstat(src, &a) == 0 && lstat(dest, &b) == 0
        && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

// ---------------------------------------------------------------------------
// Destination names owned by the running paste, so that two clipboard items
// never land on each other.
//
// A path is owned if some claimed path is spelt the same or is, on disk, the
// same object: on FAT/exFAT "A.txt" and "a.txt" are one file.  Asking the disk
// about every claim for every item would be quadratic, and inode numbers cannot
// be remembered (vfat may renumber an entry during a long paste).  So the
// entries of the destination and the claims are chained by their path with
// ASCII capitals and trailing dots ignored, and only one chain is normally
// compared on disk.  That folding decides speed, never the answer: a name the
// filesystem equates by some other rule (a FAT short name, capitals outside
// ASCII, a hard link) is noticed and compared with everything.
//
// Built, used and freed by paste_thread_fn alone.  All memory is taken before
// anything is created.
// ---------------------------------------------------------------------------
typedef struct {
    const char *path;
    int         next;     // in the same chain; -1 ends it
    bool        entry;    // some directory entry is spelt exactly so
    bool        owned;    // claimed by this paste
} DestName;

typedef struct {
    DestName *v;
    int       count, cap;
    int       listed;     // the first ones: the destination's entries, strdup'd
    int      *heads;      // nheads chains
    size_t    nheads;     // a power of two
    int      *odd;        // claims their own chain may not lead to
    int       nodd;
    char     *text;       // claimed paths that were not listed
    size_t    used, size;
} DestNames;

static size_t fold_len(const char *s) {
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '.') n--;
    return n;
}

static unsigned char fold_char(char c) {
    unsigned char u = (unsigned char)c;
    return (u >= 'A' && u <= 'Z') ? (unsigned char)(u - 'A' + 'a') : u;
}

static size_t chain_of(const DestNames *t, const char *path) {
    uint32_t h = 2166136261u;                                  // FNV-1a
    for (size_t i = 0, n = fold_len(path); i < n; i++) h = (h ^ fold_char(path[i])) * 16777619u;
    return h & (t->nheads - 1);
}

static bool same_folded(const char *a, const char *b) {
    size_t n = fold_len(a);
    if (n != fold_len(b)) return false;
    for (size_t i = 0; i < n; i++)
        if (fold_char(a[i]) != fold_char(b[i])) return false;
    return true;
}

static bool is_object(const struct stat *obj, const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && st.st_dev == obj->st_dev && st.st_ino == obj->st_ino;
}

static void names_free(DestNames *t) {
    for (int i = 0; i < t->listed; i++) free((char *)t->v[i].path);
    free(t->v);
    free(t->heads);
    free(t->odd);
    free(t->text);
    memset(t, 0, sizeof(*t));
}

static bool names_grow(DestNames *t, int cap) {
    DestName *v = realloc(t->v, (size_t)cap * sizeof(*v));
    if (!v) return false;
    t->v = v;
    t->cap = cap;
    return true;
}

static void names_link(DestNames *t, int i) {
    size_t h = chain_of(t, t->v[i].path);
    t->v[i].next = t->heads[h];
    t->heads[h] = i;
}

// List dir and make room for the claims of the clipboard's items, two each at
// most (where it already sits, where it lands).  False if out of memory.  A
// folder that cannot be listed is not an error: names_claimed() then finds
// nothing to rely on and compares with every claim.
static bool names_load(DestNames *t, const char *dir, const Clipboard *clip) {
    memset(t, 0, sizeof(*t));
    DIR *d = opendir(dir);
    if (d) {
        bool full_memory = false;
        struct dirent *e;
        while (!full_memory && (e = readdir(d))) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            if (t->count == t->cap
                && (t->cap > INT_MAX / 4 || !names_grow(t, t->cap ? t->cap * 2 : 64))) {
                full_memory = true;
                continue;
            }
            char full[MAX_PATH];
            join_path(full, dir, e->d_name);
            char *copy = strdup(full);
            if (!copy) { full_memory = true; continue; }
            t->v[t->count++] = (DestName){ .path = copy, .entry = true };
            t->listed++;
        }
        closedir(d);
        if (full_memory) return false;
    }

    if (clip->count > INT_MAX / 8) return false;
    int claims = 2 * clip->count;
    for (int i = 0; i < clip->count; i++) {
        // "dir/name", or a "(copy NN)" of it
        size_t need = strlen(dir) + strlen(clip->items[i].name) + 13;
        t->size += 2 * (need < MAX_PATH ? need : MAX_PATH);
    }
    int total = t->listed + claims;
    t->nheads = 16;
    while (t->nheads < 2 * (size_t)total) t->nheads *= 2;
    t->heads = malloc(t->nheads * sizeof(*t->heads));
    t->odd   = malloc((size_t)claims * sizeof(*t->odd) + 1);
    t->text  = malloc(t->size + 1);
    if (!t->heads || !t->odd || !t->text || !names_grow(t, total + 1)) return false;
    for (size_t h = 0; h < t->nheads; h++) t->heads[h] = -1;
    for (int i = 0; i < t->count; i++) names_link(t, i);
    return true;
}

// True if this paste already owns path, a destination
static bool names_claimed(const DestNames *t, const char *path) {
    int chain = t->heads[chain_of(t, path)];
    for (int i = chain; i >= 0; i = t->v[i].next)
        if (t->v[i].owned && strcmp(t->v[i].path, path) == 0) return true;

    // Nothing there: only the spelling could have matched
    struct stat st;
    if (lstat(path, &st) != 0) return false;

    // explained: the object at path has an entry in this chain, so path is just
    // another spelling of it under the folding above
    bool explained = false;
    for (int i = chain; i >= 0; i = t->v[i].next) {
        const DestName *k = &t->v[i];
        if (!same_folded(k->path, path)) continue;
        if (strcmp(k->path, path) != 0) {
            if (!is_object(&st, k->path)) continue;
            if (k->owned) return true;
        }
        if (k->entry) explained = true;
    }
    for (int i = 0; i < t->nodd; i++)
        if (is_object(&st, t->v[t->odd[i]].path)) return true;
    if (!explained) {
        for (int i = 0; i < t->count; i++)
            if (t->v[i].owned && is_object(&st, t->v[i].path)) return true;
    }
    return false;
}

// Own path from now on.  Called once the item has been written there (or has
// failed to be); existed says whether something answered to path before that.
static void names_claim(DestNames *t, const char *path, bool existed) {
    int i = t->heads[chain_of(t, path)];
    while (i >= 0 && strcmp(t->v[i].path, path) != 0) i = t->v[i].next;
    if (i < 0) {
        size_t len = strlen(path) + 1;
        if (t->count >= t->cap || len > t->size - t->used) return;   // sized for every claim
        memcpy(t->text + t->used, path, len);
        i = t->count++;
        t->v[i] = (DestName){ .path = t->text + t->used };
        t->used += len;
        names_link(t, i);
    }
    t->v[i].owned = true;

    struct stat st;
    if (lstat(path, &st) != 0) return;   // nothing was written
    if (!existed) t->v[i].entry = true;
    // Is path's object an entry of this chain?  If not, the filesystem equates
    // it with a name filed elsewhere
    bool explained = t->v[i].entry;
    for (int k = t->heads[chain_of(t, path)]; k >= 0 && !explained; k = t->v[k].next)
        explained = t->v[k].entry && same_folded(t->v[k].path, path) && is_object(&st, t->v[k].path);
    if (!explained || (!S_ISDIR(st.st_mode) && st.st_nlink > 1))
        t->odd[t->nodd++] = i;
}

// Generate a unique destination path: "stem (copy).ext", "stem (copy 2).ext", ...
// Returns false, leaving out unchanged, if no candidate is free.
static bool make_copy_path(const DestNames *names, const char *dir, const char *name, char *out) {
    char stem[256], ext[64];
    const char *dot = strrchr(name, '.');
    if (dot && dot != name) {
        int slen = (int)(dot - name);
        if (slen > 255) slen = 255;
        strncpy(stem, name, slen); stem[slen] = '\0';
        strncpy(ext, dot, 63); ext[63] = '\0';
    } else {
        strncpy(stem, name, 255); stem[255] = '\0';
        ext[0] = '\0';
    }
    for (int n = 1; n < 100; n++) {
        char leaf[sizeof(stem) + sizeof(ext) + 16];
        if (n == 1) snprintf(leaf, sizeof(leaf), "%s (copy)%s", stem, ext);
        else        snprintf(leaf, sizeof(leaf), "%s (copy %d)%s", stem, n, ext);
        if (strlen(dir) + strlen(leaf) + 2 > MAX_PATH) break;   // would be truncated
        char candidate[MAX_PATH];
        join_path(candidate, dir, leaf);
        // Free only if nothing is there (lstat: a dangling symlink counts)
        struct stat st;
        if (lstat(candidate, &st) != 0 && errno == ENOENT && !names_claimed(names, candidate)) {
            copy_str(out, candidate, MAX_PATH);
            return true;
        }
    }
    return false;
}

// The most folders that can lie above a destination path shorter than MAX_PATH,
// with room for symlinks that lead deeper than the path's own text
#define MAX_ANCESTORS 1024

// True if a folder on the clipboard is dest_dir or one of the folders above it:
// copying it there would copy the copy, without end.  The parents are found by
// appending "/..", which the kernel resolves from where the path really leads,
// and compared by device and inode, so another spelling, a symlinked folder or
// a second mount point of the same folder all count.  A symlink on the
// clipboard is copied as a link and never matches.  A second mount of a folder
// below a source hides the source from this walk; paste_thread_fn covers that.
// Kept out of line: its buffers must not be part of every level of
// walk_overwrite()'s recursion.
__attribute__((noinline))
static bool pasting_into_itself(const AppContext *ctx, const char *dest_dir) {
    struct { dev_t dev; ino_t ino; } above[MAX_ANCESTORS];
    int  depth = 0;
    char up[MAX_PATH + 3 * MAX_ANCESTORS];
    copy_str(up, dest_dir, sizeof(up));
    size_t len = strlen(up);
    while (depth < MAX_ANCESTORS && len + 4 <= sizeof(up)) {
        struct stat st;
        if (stat(up, &st) != 0) break;
        // "/.." of the root is the root again
        if (depth > 0 && st.st_dev == above[depth - 1].dev && st.st_ino == above[depth - 1].ino) break;
        above[depth].dev = st.st_dev;
        above[depth].ino = st.st_ino;
        depth++;
        memcpy(up + len, "/..", 4);
        len += 3;
    }

    for (int i = 0; i < ctx->clipboard.clip.count; i++) {
        struct stat st;
        if (lstat(ctx->clipboard.clip.items[i].src_path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        for (int j = 0; j < depth; j++)
            if (st.st_dev == above[j].dev && st.st_ino == above[j].ino) return true;
    }
    return false;
}

// The folders the clipboard's items are in.  A destination entry can only be an
// item if the folder holding it is one of these, which saves comparing every
// entry with every item.
#define ITEM_FOLDERS 4
typedef struct {
    struct stat st[ITEM_FOLDERS];
    int  fd[ITEM_FOLDERS];   // held open: vfat may renumber a folder nobody holds
    int  count;
    bool unknown;            // one is not recorded: any folder may hold an item
} ItemFolders;

static bool is_item_folder(const ItemFolders *f, const struct stat *dir) {
    for (int i = 0; i < f->count; i++)
        if (dir->st_dev == f->st[i].st_dev && dir->st_ino == f->st[i].st_ino) return true;
    return f->unknown;
}

static void item_folders_load(ItemFolders *f, const Clipboard *clip) {
    f->count = 0;
    f->unknown = false;
    char last[MAX_PATH] = "";
    for (int i = 0; i < clip->count && !f->unknown; i++) {
        char parent[MAX_PATH];
        copy_str(parent, clip->items[i].src_path, sizeof(parent));
        char *slash = strrchr(parent, '/');
        if (!slash) { f->unknown = true; break; }
        slash[slash == parent] = '\0';                  // "/x" is in "/"
        if (strcmp(parent, last) == 0) continue;
        copy_str(last, parent, sizeof(last));

        struct stat st;
        int fd = open(parent, O_RDONLY | O_DIRECTORY);
        if (fd < 0 || fstat(fd, &st) != 0) {
            f->unknown = true;
        } else if (!is_item_folder(f, &st)) {
            if (f->count == ITEM_FOLDERS) {
                f->unknown = true;
            } else {
                f->st[f->count] = st;
                f->fd[f->count++] = fd;
                continue;                               // keeps fd
            }
        }
        if (fd >= 0) close(fd);
    }
}

static void item_folders_close(ItemFolders *f) {
    for (int i = 0; i < f->count; i++) close(f->fd[i]);
}

// True if path is, on disk, something on the clipboard
static bool on_clipboard(const AppContext *ctx, const struct stat *obj) {
    for (int i = 0; i < ctx->clipboard.clip.count; i++)
        if (is_object(obj, ctx->clipboard.clip.items[i].src_path)) return true;
    return false;
}

// Whether an Overwrite copy of src onto dest would write into something on the
// clipboard (REFUSE_INTO_ITSELF): create or replace an entry inside a source
// folder, or replace a source.  The destination can get there through a
// symlink, or because it holds a source (x/y/y copied into x merges into x/y).
// Walks only what copy_path() would: a folder merges through a symlink, a file
// replaces one without following it.  inside says that dest lies within a
// source folder; merging elsewhere, through a symlink or not, is no reason to
// refuse.  held says that dest's folder may hold an item.  REFUSE_UNREADABLE if
// a folder that has to be looked through cannot be.
static PasteRefusal walk_overwrite(const AppContext *ctx, const ItemFolders *folders,
                                   const char *src, const char *dest,
                                   bool inside, bool held, const PasteProgress *prog) {
    struct stat from, to;
    if (prog->abort_requested || lstat(src, &from) != 0) return REFUSE_NONE;
    if (lstat(dest, &to) != 0)                     // it would be created
        return inside ? REFUSE_INTO_ITSELF : REFUSE_NONE;
    if (S_ISLNK(from.st_mode)) return REFUSE_NONE; // a link never replaces an entry
    if (!S_ISDIR(from.st_mode))                    // nor does a file replace a folder
        return !S_ISDIR(to.st_mode) && (inside || (held && on_clipboard(ctx, &to)))
               ? REFUSE_INTO_ITSELF : REFUSE_NONE;

    if (S_ISLNK(to.st_mode)) {
        if (stat(dest, &to) != 0 || !S_ISDIR(to.st_mode)) return REFUSE_NONE;
        // Where the link really leads: a source folder or inside one, or not
        inside = pasting_into_itself(ctx, dest);
    } else {
        if (!S_ISDIR(to.st_mode)) return REFUSE_NONE;
        inside = inside || (held && on_clipboard(ctx, &to));
    }
    held = is_item_folder(folders, &to);

    DIR *dir = opendir(src);
    if (!dir) {
        vtree_log("[paste] opendir FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
        return REFUSE_UNREADABLE;
    }
    PasteRefusal why = REFUSE_NONE;
    while (why == REFUSE_NONE) {
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno != 0) {
                vtree_log("[paste] readdir FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
                why = REFUSE_UNREADABLE;
            }
            break;
        }
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (strlen(src) + strlen(e->d_name) + 2 >= MAX_PATH) continue;   // not copied
        char s_sub[MAX_PATH], d_sub[MAX_PATH];
        join_path(s_sub, src,  e->d_name);
        join_path(d_sub, dest, e->d_name);
        why = walk_overwrite(ctx, folders, s_sub, d_sub, inside, held, prog);
    }
    closedir(dir);
    return why;
}

// True if the copy loop will not write item i to dest but to a "(copy)" name:
// dest is owned already, or an earlier item of the same name will own it
static bool is_redirected(const Clipboard *clip, const DestNames *names, const char *dest, int i) {
    if (names_claimed(names, dest)) return true;
    for (int j = 0; j < i; j++)
        if (strcmp(clip->items[j].name, clip->items[i].name) == 0) return true;
    return false;
}

// Why an Overwrite copy into dest_dir may not go ahead, or REFUSE_NONE.  An
// item that sits at its destination is not copied, and one that is redirected
// lands where nothing is, so neither is walked.
static PasteRefusal check_overwrite(const AppContext *ctx, const char *dest_dir,
                                    const DestNames *names, const bool *sits,
                                    const PasteProgress *prog) {
    const Clipboard *clip = &ctx->clipboard.clip;
    ItemFolders folders;
    item_folders_load(&folders, clip);
    struct stat dir;
    bool held = stat(dest_dir, &dir) != 0 || is_item_folder(&folders, &dir);

    PasteRefusal why = REFUSE_NONE;
    for (int i = 0; i < clip->count && why == REFUSE_NONE; i++) {
        char d[MAX_PATH]; join_path(d, dest_dir, clip->items[i].name);
        struct stat there;
        if (sits[i] || lstat(d, &there) != 0 || is_redirected(clip, names, d, i)) continue;
        why = walk_overwrite(ctx, &folders, clip->items[i].src_path, d, false, held, prog);
    }
    item_folders_close(&folders);
    return why;
}

// Say why nothing was pasted.  The clipboard is left as it is.
static void refuse_paste(AppContext *ctx, PasteRefusal why) {
    if (why == REFUSE_INTO_ITSELF) {
        vtree_log("[paste] refused: the paste would write into its own source\n");
        dialogs_message_open(ctx, tr("Error_CannotPasteTitle"), tr("Error_PasteIntoSelf"));
    } else if (why == REFUSE_UNREADABLE) {
        vtree_log("[paste] refused: a folder could not be checked\n");
        // Error_NoMemory's text is "Nothing was changed", which is what applies
        dialogs_message_open(ctx, tr("Error_CannotPasteTitle"), tr("Error_NoMemory"));
    } else {
        vtree_log("[paste] refused: out of memory\n");
        dialogs_message_open(ctx, tr("Error_NoMemoryTitle"), tr("Error_NoMemory"));
    }
    ctx->explorer.current_mode = MODE_EXPLORER;
}

// Count clipboard items whose destination already exists in the given pane
static int count_paste_conflicts(const AppContext *ctx, int pane_idx) {
    const AppState *s = &ctx->explorer.panes[pane_idx];
    int n = 0;
    for (int i = 0; i < ctx->clipboard.clip.count; i++) {
        char d[MAX_PATH]; join_path(d, s->current_path, ctx->clipboard.clip.items[i].name);
        if (access(d, F_OK) == 0) n++;
    }
    return n;
}

// True if item i of a move has already gone along with an earlier one: its
// source is no longer there, and an earlier item is the same path (marked in
// both panes) or a folder above it
static bool already_moved(const Clipboard *clip, int i) {
    const char *src = clip->items[i].src_path;
    struct stat st;
    // A path that may have been cut short proves nothing
    if (strlen(src) >= MAX_PATH - 1 || lstat(src, &st) == 0 || errno != ENOENT) return false;
    for (int j = 0; j < i; j++) {
        size_t n = strlen(clip->items[j].src_path);
        if (strncmp(src, clip->items[j].src_path, n) == 0 && (src[n] == '\0' || src[n] == '/'))
            return true;
    }
    return false;
}

// Background thread: performs the actual copy/move work
static void *paste_thread_fn(void *arg) {
    AppContext      *ctx      = arg;
    PasteState      *st       = ctx->paste;
    PasteProgress   *prog     = &st->progress;
    const Clipboard *clip     = &ctx->clipboard.clip;
    PasteConflict    res      = st->res;
    int              pane_idx = st->pane_idx;
    const AppState  *s        = &ctx->explorer.panes[pane_idx];

    // Quick file count pass so the display can show "X / N files".  It visits
    // every source folder before anything is created, so it also catches a
    // destination that is inside a source by way of a second mount point.
    struct stat dest_st;
    bool into_itself = false;
    int total = 0;
    if (stat(s->current_path, &dest_st) != 0) memset(&dest_st, 0, sizeof(dest_st));
    for (int i = 0; i < st->prog_total; i++)
        total += count_files(clip->items[i].src_path, &dest_st, &into_itself);
    if (into_itself) {
        st->refusal = REFUSE_INTO_ITSELF;
        st->done = true;
        return NULL;
    }
    prog->files_total = total;

    DestNames names;
    bool *sits = calloc((size_t)st->prog_total + 1, sizeof(*sits));  // item is already what is at its destination
    if (!names_load(&names, s->current_path, clip) || !sits) {
        st->refusal = REFUSE_NO_MEMORY;
        goto out;
    }

    // An item already at its destination owns that name from the start
    for (int i = 0; i < st->prog_total; i++) {
        char d[MAX_PATH]; join_path(d, s->current_path, clip->items[i].name);
        sits[i] = sits_at(clip->items[i].src_path, d);
        if (sits[i]) names_claim(&names, d, true);
    }

    // Only an Overwrite copy merges into what is already there: Skip and Keep
    // Both leave it alone, and a move never merges into a folder or writes
    // through a symlink.  All items are checked before the first is copied.
    if (clip->op == OP_COPY && res == PC_OVERWRITE) {
        st->refusal = check_overwrite(ctx, s->current_path, &names, sits, prog);
        if (st->refusal != REFUSE_NONE) goto out;
    }

    for (int i = 0; i < st->prog_total && !prog->abort_requested; i++) {
        const char *src  = clip->items[i].src_path;
        const char *name = clip->items[i].name;
        char d[MAX_PATH]; join_path(d, s->current_path, name);

        // Nothing to copy onto itself, however the destination was reached:
        // rewriting a file in place only puts it at risk
        if (clip->op == OP_COPY && sits[i] && res != PC_KEEP_BOTH) {
            st->prog_cur++;
            continue;
        }

        // Set top-level item name as initial display; copy_path_r will refine it per-file
        copy_str(prog->name, name, sizeof(prog->name));
        prog->name[MAX_PATH - 1] = '\0';
        copy_str(prog->copy_root, src, sizeof(prog->copy_root));
        prog->copy_root[MAX_PATH - 1] = '\0';

        // Decided before this item is touched; it only affects the count
        bool gone = clip->op == OP_CUT && already_moved(clip, i);

        // A name owned by another item is never landed on, whatever the answer
        // to the conflict prompt was
        bool claimed  = !sits[i] && names_claimed(&names, d);
        bool conflict = (access(d, F_OK) == 0);
        if (conflict && res == PC_SKIP && !claimed) { st->prog_cur++; continue; }
        if (claimed || (conflict && res == PC_KEEP_BOTH)) {
            if (!make_copy_path(&names, s->current_path, name, d)) {
                vtree_log("[paste] no free copy name, skipped: %s\n", src);
                if (!gone) st->failed++;
                st->prog_cur++;
                continue;
            }
        }
        struct stat before;
        bool existed = (lstat(d, &before) == 0);
        bool failed = false;    // a user's abort is not a failure
        if (clip->op == OP_COPY) {
            failed = copy_path(src, d, prog) != 0 && !prog->abort_requested;
        } else {
            if (rename(src, d) != 0) {
                int err = errno;
                if (err != EXDEV) {
                    vtree_log("[move] rename FAILED: %s -> %s (errno %d: %s)\n",
                              src, d, err, strerror(err));
                    failed = true;
                } else {
                    // Cross-device move: the source may only be removed once the whole
                    // copy is complete and flushed to the destination (durable copy).
                    int cr = copy_path_durable(src, d, prog);
                    if (!prog->abort_requested && cr == 0) {
                        failed = delete_path(src) != 0;
                    } else {
                        vtree_log("[move] cross-device copy incomplete (result %d%s); source kept: %s\n",
                                  cr, prog->abort_requested ? ", aborted" : "", src);
                        failed = !prog->abort_requested;
                    }
                }
            }
        }
        // An item left because it is already in place, or one that went with
        // an earlier item, is no failure
        if (failed && !gone && !(sits[i] && res != PC_KEEP_BOTH)) st->failed++;
        names_claim(&names, d, existed);
        st->prog_cur++;
    }

out:
    free(sits);
    names_free(&names);
    st->done = true;
    return NULL;
}

// Kick off a background paste; completion is polled by paste_poll()
static void paste_begin(AppContext *ctx, PasteConflict res, int pane_idx) {
    PasteState *st = ctx->paste;
    if (res == PC_CANCEL) { st->conflict_active = false; st->dest_active = false; return; }

    st->res                      = res;
    st->pane_idx                 = pane_idx;
    st->progress.abort_requested = false;
    st->done                     = false;
    st->refusal                  = REFUSE_NONE;
    st->failed                   = 0;
    st->prog_cur                = 0;
    st->prog_total               = ctx->clipboard.clip.count;
    st->progress.name[0]         = '\0';
    st->progress.files_done      = 0;
    st->progress.files_total     = 0;
    st->progress.bytes_done      = 0;
    st->progress.bytes_total     = 0;
    st->progress.copy_root[0]    = '\0';

    st->conflict_active = false;
    st->dest_active     = false;

    st->running = true;
    if (pthread_create(&st->tid, NULL, paste_thread_fn, ctx) != 0) {
        vtree_log("[paste] pthread_create FAILED (errno %d: %s)\n", errno, strerror(errno));
        st->running = false;
        refuse_paste(ctx, REFUSE_NO_MEMORY);   // nothing was pasted: say so
    }
}

// The destination is settled: ask about existing names, or start at once
static void paste_into(AppContext *ctx, int pane_idx) {
    PasteState *st = ctx->paste;
    st->dest_pane      = pane_idx;
    if (pasting_into_itself(ctx, ctx->explorer.panes[pane_idx].current_path)) {
        refuse_paste(ctx, REFUSE_INTO_ITSELF);
        return;
    }
    st->conflict_count = count_paste_conflicts(ctx, pane_idx);
    if (st->conflict_count > 0) {
        st->conflict_active = true;
        st->conflict_sel    = 0;
    } else {
        paste_begin(ctx, PC_OVERWRITE, pane_idx);
    }
}

static void open_dest_picker(AppContext *ctx) {
    ctx->paste->dest_active = true;
    ctx->paste->dest_sel    = 1 - ctx->explorer.active_pane;
}

void paste_request(AppContext *ctx) {
    bool diff_paths = !ctx->config.cfg.single_pane &&
        strcmp(ctx->explorer.panes[0].current_path, ctx->explorer.panes[1].current_path) != 0;
    if (diff_paths && ctx->config.cfg.paste_to_opposite) {
        paste_into(ctx, 1 - ctx->explorer.active_pane);
    } else if (diff_paths) {
        open_dest_picker(ctx);
    } else {
        paste_into(ctx, ctx->explorer.active_pane);
    }
}

void paste_choose_symlink_dest(AppContext *ctx) {
    ctx->paste->do_symlink_after_dest = true;
    open_dest_picker(ctx);
}

void paste_dest_close(AppContext *ctx) {
    ctx->paste->dest_active           = false;
    ctx->paste->do_symlink_after_dest = false;
}

void paste_conflict_close(AppContext *ctx) {
    ctx->paste->conflict_active = false;
}

bool paste_modal_is_active(AppContext *ctx) {
    return ctx->paste->dest_active || ctx->paste->conflict_active;
}

int paste_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    PasteState *st = ctx->paste;
    // ── Destination picker ────────────────────────────────────
    if (st->dest_active) {
        if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
            paste_dest_close(ctx);
            ui_sound_back(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP || btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
            st->dest_sel = 0;
            ui_sound_navigate(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
            st->dest_sel = 1;
            ui_sound_navigate(ctx);
        } else if (btn == ctx->config.cfg.k_confirm) {
            st->dest_pane   = st->dest_sel;  // 0 = left, 1 = right
            st->dest_active = false;
            ui_sound_confirm(ctx);
            if (st->do_symlink_after_dest) return st->dest_pane;
            paste_into(ctx, st->dest_pane);
        }
    // ── Conflict modal ────────────────────────────────────────
    } else if (st->conflict_active) {
        if (btn == ctx->config.cfg.k_back || btn == ctx->config.cfg.k_menu) {
            st->conflict_active = false;
            ui_sound_back(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
            st->conflict_sel = (st->conflict_sel - 1 + PC_MAX) % PC_MAX;
            ui_sound_navigate(ctx);
        } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
            st->conflict_sel = (st->conflict_sel + 1) % PC_MAX;
            ui_sound_navigate(ctx);
        } else if (btn == ctx->config.cfg.k_confirm) {
            ui_sound_confirm(ctx);
            paste_begin(ctx, (PasteConflict)st->conflict_sel, st->dest_pane);
        }
    }
    return -1;
}

bool paste_is_running(AppContext *ctx) {
    return ctx->paste->running;
}

void paste_abort_request(AppContext *ctx) {
    ctx->paste->progress.abort_requested = true;
}

bool paste_poll(AppContext *ctx) {
    PasteState *st = ctx->paste;
    if (!(st->running && st->done)) return false;
    pthread_join(st->tid, NULL);
    st->running = false;
    if (st->refusal != REFUSE_NONE) {
        refuse_paste(ctx, st->refusal);
        return true;
    }
    fileactions_clipboard_clear(ctx);
    load_dir(ctx, 0, ctx->explorer.panes[0].current_path);
    load_dir(ctx, 1, ctx->explorer.panes[1].current_path);
    ctx->explorer.current_mode = MODE_EXPLORER;
    if (st->failed > 0) dialogs_failures_open(ctx, st->failed, st->prog_total);
    return true;
}

// ---------------------------------------------------------------------------
// Paste modal draw helpers
// ---------------------------------------------------------------------------
// The natural width of text in f, through the fit cache (a hit unless it changed)
static int paste_natural_w(AppContext *ctx, TTF_Font *f, const char *text) {
    char out[TEXT_FIT_OUT_LEN];
    return f ? ui_fit_text(ctx, f, text, UI_DIM_MAX, false, out) : 0;
}

static void draw_paste_dest(AppContext *ctx) {
    const PasteState *st = ctx->paste;
    const char *title = st->do_symlink_after_dest ? tr("Paste_SymlinkDestTitle") : tr("Paste_DestTitle");
    const char *dest_labels[2] = { tr("Paste_LeftPane"), tr("Paste_RightPane") };
    // "<pane>  <path>" per row.  The path is a display copy (control bytes as '?', a long one kept
    // from its end) and is fitted separately from the label, with an ellipsis at its start, so the
    // end of a long path (the part that tells the panes apart) stays visible.
    char prefix[2][64], path[2][TEXT_FIT_SRC_LEN], line[2][TEXT_FIT_OUT_LEN + 64];
    FlatRow rows[2];
    int content = paste_natural_w(ctx, ctx->render.font_header, title);
    for (int i = 0; i < 2; i++) {
        text_fit_sanitise_tail(ctx->explorer.panes[i].current_path, path[i], sizeof(path[i]));
        snprintf(prefix[i], sizeof(prefix[i]), "%-10s  ", dest_labels[i]);
        text_fit_trim_partial(prefix[i]);
        content = SDL_max(content, paste_natural_w(ctx, ctx->render.font_menu, prefix[i]) +
                                   paste_natural_w(ctx, ctx->render.font_menu, path[i]));
    }
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 400), .content_w = content,
                                 .has_title = true, .has_hint = false, .rows = 2, .sel = st->dest_sel };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    // The room a row's label has (no icon, no chevron), then each path fitted to what the pane label leaves
    FlatRowParts rp;
    const SDL_Rect probe = { mod.list.x, mod.list.y, mod.list.w, mod.row_pitch };
    flat_row_parts(&fm, &probe, false, false, &rp);
    for (int i = 0; i < 2; i++) {
        char fit[TEXT_FIT_OUT_LEN];
        // (a little less than the whole room: the joined text is measured again, kerning may add a pixel)
        const int room = SDL_max(0, rp.label.w - paste_natural_w(ctx, ctx->render.font_menu, prefix[i]) - ui_len(ctx, 2));
        if (ctx->render.font_menu) ui_fit_text(ctx, ctx->render.font_menu, path[i], room, true, fit);
        else fit[0] = '\0';
        snprintf(line[i], sizeof(line[i]), "%s%s", prefix[i], fit);
        rows[i] = (FlatRow){ NULL, line[i], false, false, false, false };
    }
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_list_rows(ctx, &mod, rows, 2, st->dest_sel);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

static void draw_paste_conflict(AppContext *ctx) {
    const PasteState *st = ctx->paste;
    char title[48];
    snprintf(title, sizeof(title), tr("Paste_ConflictTitle"), st->conflict_count);
    text_fit_trim_partial(title);
    FlatRow rows[PC_MAX];
    int content = paste_natural_w(ctx, ctx->render.font_header, title);
    for (int i = 0; i < PC_MAX; i++) {
        rows[i] = (FlatRow){ NULL, tr(pc_labels[i]), false, false, false, false };
        content = SDL_max(content, paste_natural_w(ctx, ctx->render.font_menu, rows[i].label));
    }
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ui_len(ctx, 400), .content_w = content,
                                 .has_title = true, .has_hint = false, .rows = PC_MAX, .sel = st->conflict_sel };
    FlatModal mod;
    flat_modal_layout(&fm, &spec, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_list_rows(ctx, &mod, rows, PC_MAX, st->conflict_sel);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

// The progress modal's box.  It has a fixed width (the screen less len(80), as Disk Info's) that
// does not depend on the texts, which change every frame; they are fitted to the box.  So the box
// does not resize as the name and the counts change, and no text is measured at its natural width.
static void progress_modal_layout(AppContext *ctx, FlatModal *mod) {
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ctx->render.view_w - ui_len(ctx, 80), .content_w = 0,
                                 // (Cancel stays on a short screen: the title and the body give way first)
                                 .has_title = true, .has_hint = true, .protect_hint = true, .body_lines = 3 };
    flat_modal_layout(&fm, &spec, mod);
}

static void draw_paste_progress(AppContext *ctx) {
    const PasteState    *st       = ctx->paste;
    const PasteProgress *progress = &st->progress;
    const FlatPalette *P = ui_flat_palette(ctx);
    const char *title = (ctx->clipboard.clip.op == OP_COPY) ? tr("Paste_CopyingTitle") : tr("Paste_MovingTitle");
    // The name is written by the copy thread: take one copy, shown with control bytes as '?'
    char name[TEXT_FIT_SRC_LEN];
    text_fit_sanitise(progress->name, name, sizeof(name));

    // Second row: file count + byte progress for current file
    long long bdone  = progress->bytes_done;
    long long btotal = progress->bytes_total;
    int       pfd    = progress->files_done;
    int       pft    = progress->files_total;
    char prog[80];
    long long filled_done, filled_total;      // the bar's fraction (ui_flat_progress clamps it)
    const char *file_word = (pft == 1) ? "file" : "files";
    if (btotal > 0) {
        char done_str[16], total_str[16];
        format_size(bdone,  done_str);
        format_size(btotal, total_str);
        if (pft > 0)
            snprintf(prog, sizeof(prog), "%d / %d %s   %s / %s",
                     pfd, pft, file_word, done_str, total_str);
        else if (pfd > 0)
            snprintf(prog, sizeof(prog), "%d %s   %s / %s",
                     pfd, pfd == 1 ? "file" : "files", done_str, total_str);
        else
            snprintf(prog, sizeof(prog), "%s / %s", done_str, total_str);
        filled_done = bdone; filled_total = btotal;
    } else if (pft > 0) {
        snprintf(prog, sizeof(prog), "%d / %d %s", pfd, pft, file_word);
        filled_done = pfd; filled_total = pft;
    } else if (pfd > 0) {
        snprintf(prog, sizeof(prog), "%d %s", pfd, pfd == 1 ? "file" : "files");
        filled_done = 0; filled_total = 0;
    } else {
        snprintf(prog, sizeof(prog), tr("Paste_Progress"), st->prog_cur, st->prog_total);
        filled_done = st->prog_cur; filled_total = st->prog_total;
    }
    // (The counters are written by the copy thread and may run ahead of their totals for a
    // moment: ui_flat_progress clamps the fill, as the old code did, so it never leaves the bar)

    // [B] Cancel: the button main.c reads while a paste runs (k_back)
    const HintSpec hs = { tr("Hint_Prog_Cancel"), NULL, { HINT_PROT_PROG_CANCEL, false, false }, false };

    // Three body lines: the name, the counts (dim) and the bar's band
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    FlatModal mod;
    progress_modal_layout(ctx, &mod);
    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, title);
    ui_flat_body_line(ctx, &mod, 0, name, P->modal_text);
    ui_flat_body_line(ctx, &mod, 1, prog, P->modal_dim);
    if (mod.body_lines_shown >= 3) {
        const int bar_h = SDL_min(ui_len(ctx, 6), fm.line_h);
        SDL_Rect track = { mod.body.x, mod.body.y + 2 * fm.line_h + (fm.line_h - bar_h) / 2, mod.body.w, bar_h };
        ui_flat_progress(ctx, &track, filled_done, filled_total);
    }
    ui_flat_hints(ctx, &mod, &hs);
    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}

void paste_draw(AppContext *ctx) {
    // Paste destination picker overlay
    if (ctx->explorer.current_mode == MODE_CONTEXT_MENU && ctx->paste->dest_active)
        draw_paste_dest(ctx);

    // Paste conflict overlay (on top of context menu)
    if (ctx->explorer.current_mode == MODE_CONTEXT_MENU && ctx->paste->conflict_active)
        draw_paste_conflict(ctx);

    // Copy/move progress overlay (topmost — blocks all other interaction)
    if (ctx->paste->running) draw_paste_progress(ctx);
}
