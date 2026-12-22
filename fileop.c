/* syscall() is not POSIX: -D_POSIX_C_SOURCE alone does not declare it.
 * Must precede every #include. */
#define _DEFAULT_SOURCE

#include "fileop.h"
#include "perf.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/vfs.h>
#ifdef __linux__
#  include <sys/syscall.h>
#  ifdef SYS_copy_file_range
#    define HAVE_CFR 1
// The kernel's copy_file_range takes loff_t* offsets, which are always 64-bit.
// Use int64_t (not off_t) so the pointed-to storage is 8 bytes regardless of
// _FILE_OFFSET_BITS — otherwise a 32-bit build would hand the kernel a 4-byte
// pointer and the offset write-back would clobber 4 adjacent bytes.
static ssize_t do_cfr(int in, int64_t *off_in, int out, int64_t *off_out, size_t len) {
    return syscall(SYS_copy_file_range, in, off_in, out, off_out, len, 0);
}
#  endif
#endif

// Safe bounded string copy: always NUL-terminates dst and never overruns it.
// Unlike strncpy, dst is left a valid C string even when src >= dst_size — the
// source of several latent over-reads, so this is the project-wide replacement.
void copy_str(char* dst, const char* src, size_t dst_size) {
    if (dst_size == 0) return;
    size_t n = strnlen(src, dst_size - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

char* trim(char* str) {
    char* end;
    while (isspace((unsigned char)*str)) str++;
    if (*str == 0) return str;
    end = str + strlen(str) - 1;
    while (end > str && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return str;
}

// Safe path join: avoids double-slash when dir is "/"
void join_path(char* out, const char* dir, const char* name) {
    if (strcmp(dir, "/") == 0)
        snprintf(out, MAX_PATH, "/%s", name);
    else
        snprintf(out, MAX_PATH, "%s/%s", dir, name);
}

void format_size(long long bytes, char* out) {
    if      (bytes < 1024)             snprintf(out, 16, "%lld B",   bytes);
    else if (bytes < 1024 * 1024)      snprintf(out, 16, "%.1f KB",  bytes / 1024.0);
    else if (bytes < 1024LL * 1024 * 1024) snprintf(out, 16, "%.1f MB", bytes / 1048576.0);
    else                               snprintf(out, 16, "%.1f GB",  bytes / 1073741824.0);
}

static int sort_files(const void* a, const void* b) {
    const FileEntry* f1 = (const FileEntry*)a;
    const FileEntry* f2 = (const FileEntry*)b;
    if  (f1->is_dir && !f2->is_dir) return -1;
    if (!f1->is_dir &&  f2->is_dir) return  1;
    return strcasecmp(f1->name, f2->name);
}

bool load_dir(AppContext *ctx, int p_idx, const char* path) {
    vtree_log("[load_dir] pane %d: %s\n", p_idx + 1, path);
    perf_mark("load_dir");
    DIR* dir = opendir(path);
    if (!dir) { vtree_log("[load_dir] opendir FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno)); return false; }

    AppState* s = &ctx->explorer.panes[p_idx];

    int cap = (s->file_capacity > 0) ? s->file_capacity : FILES_INIT_CAP;
    FileEntry *buf = realloc(s->files, cap * sizeof(FileEntry));
    if (!buf) {
        vtree_log("[load_dir] alloc FAILED (cap=%d)\n", cap);
        closedir(dir);
        return false;
    }
    s->files = buf;
    s->file_capacity = cap;

    // A reload passes the same path, so it does not count as moving away
    if (strcmp(s->current_path, path) != 0) s->keep_start_dir = false;
    copy_str(s->current_path, path, MAX_PATH);
    s->file_count = 0; s->selected_index = 0; s->scroll_offset = 0;

    if (strcmp(path, "/") != 0) {
        strcpy(s->files[0].name, "..");
        s->files[0].is_dir = true; s->files[0].is_link = false; s->files[0].size = 0; s->files[0].marked = false;
        s->file_count = 1;
    }

    struct dirent* e;
    while ((e = readdir(dir))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (!ctx->config.cfg.show_hidden && e->d_name[0] == '.') continue;

        if (s->file_count >= s->file_capacity) {
            int new_cap = s->file_capacity * 2;
            FileEntry *grown = realloc(s->files, new_cap * sizeof(FileEntry));
            if (!grown) {
                vtree_log("[load_dir] realloc FAILED at %d entries, stopping here\n", s->file_count);
                break;
            }
            s->files = grown;
            s->file_capacity = new_cap;
        }

        char full[MAX_PATH];
        join_path(full, path, e->d_name);
        struct stat lst, st;
        if (lstat(full, &lst) == 0) {
            bool link = S_ISLNK(lst.st_mode);
            struct stat *info = &lst;
            if (link && stat(full, &st) == 0) info = &st;
            copy_str(s->files[s->file_count].name, e->d_name, sizeof(s->files[s->file_count].name));
            s->files[s->file_count].is_dir  = S_ISDIR(info->st_mode);
            s->files[s->file_count].is_link = link;
            s->files[s->file_count].size    = (long long)info->st_size;
            s->files[s->file_count].marked  = false;
            s->file_count++;
        }
    }
    closedir(dir);

    int start = (s->file_count > 0 && strcmp(s->files[0].name, "..") == 0) ? 1 : 0;
    qsort(&s->files[start], s->file_count - start, sizeof(FileEntry), sort_files);
    perf_mark("load_dir done");
    vtree_log("[load_dir] pane %d: %d entries loaded\n", p_idx + 1, s->file_count);
    return true;
}

// ---- copy_path helpers ----

// Copies file data from src to dst. Tries copy_file_range (kernel 4.5+, stays in-kernel)
// and falls back to a read/write loop on ENOSYS/EXDEV/EINVAL (e.g. kernel 4.4, cross-device).
// Updates prog->bytes_done/total for progress display and checks
// prog->abort_requested for cancellation.
#define COPY_CHUNK (16LL * 1024 * 1024)  // 16 MB per cfr chunk — balance progress vs syscall overhead
static int copy_file_data(FILE *src, FILE *dst, off_t file_size, PasteProgress *prog) {
    prog->bytes_total = (long long)file_size;
    prog->bytes_done  = 0;

#ifdef HAVE_CFR
    if (file_size > 0) {
        int64_t off_in = 0, off_out = 0;   // 64-bit to match the kernel's loff_t*
        // Probe support with first chunk
        size_t chunk = (size_t)(file_size < COPY_CHUNK ? file_size : COPY_CHUNK);
        ssize_t r = do_cfr(fileno(src), &off_in, fileno(dst), &off_out, chunk);
        int fallback = 0;
        if (r < 0 && (errno == ENOSYS || errno == EXDEV || errno == EINVAL)) {
            fallback = 1;               // not supported for this pair of files
        } else if (r < 0) {
            return -1;
        } else {
            prog->bytes_done += r;
            off_t remaining = file_size - r;
            if (r == 0) fallback = 1;   // 0 before file_size is not success (F7)
            while (!fallback && remaining > 0 && !prog->abort_requested) {
                chunk = (size_t)(remaining < COPY_CHUNK ? remaining : COPY_CHUNK);
                r = do_cfr(fileno(src), &off_in, fileno(dst), &off_out, chunk);
                if (r < 0) return -1;
                if (r == 0) { fallback = 1; break; }   // premature 0: redo with read/write
                remaining -= r;
                prog->bytes_done += r;
            }
            if (!fallback) return prog->abort_requested ? -1 : 0;
        }
        if (prog->abort_requested) return -1;
        // Redo the whole file with read/write: rewind both streams, discard any
        // partial destination data, and restart progress.
        rewind(src);
        rewind(dst);
        if (ftruncate(fileno(dst), 0) != 0) {
            int e = errno;
            vtree_log("[copy] ftruncate FAILED (errno %d: %s)\n", e, strerror(e));
            errno = e;   // the caller logs it with the paths
            return -1;
        }
        prog->bytes_done = 0;
    }
#else
    (void)file_size;
#endif
    char buf[32768];
    for (;;) {
        if (prog->abort_requested) return -1;
        size_t n = fread(buf, 1, sizeof(buf), src);
        if (n > 0) {
            if (fwrite(buf, 1, n, dst) != n) return -1;
            prog->bytes_done += n;
        }
        if (n < sizeof(buf)) {
            // Short read: either a read error or true end of file
            if (ferror(src)) return -1;
            if (feof(src)) break;
        }
    }
    return 0;
}

// Recursively count regular files under path (used for the paste's file total).
// Sets *seen if path, or any folder below it, is the object avoid describes.
int count_files(const char *path, const struct stat *avoid, bool *seen) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) return 1;
    if (!S_ISDIR(st.st_mode)) return 0;
    if (st.st_dev == avoid->st_dev && st.st_ino == avoid->st_ino) *seen = true;
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[MAX_PATH];
        join_path(sub, path, e->d_name);
        n += count_files(sub, avoid, seen);
    }
    closedir(d);
    return n;
}

// (dev, ino) pairs for cycle detection during directory traversal
#define MAX_VISIT 512
typedef struct { dev_t dev; ino_t ino; } InodePair;

static int copy_path_r(const char *src, const char *dest,
                       InodePair *vis, int *nvis, int durable, PasteProgress *prog);

// fsync a directory so that names created in it reach storage. Filesystems that
// cannot sync a directory (EINVAL/ENOTSUP/EOPNOTSUPP) are tolerated; any other
// failure, including failing to open it, is an error.
static int fsync_dir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        vtree_log("[copy] open dir for fsync FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        return -1;
    }
    int rc = 0;
    if (fsync(fd) != 0) {
        int e = errno;
        if (e != EINVAL && e != ENOTSUP && e != EOPNOTSUPP) {
            vtree_log("[copy] fsync dir FAILED: %s (errno %d: %s)\n", path, e, strerror(e));
            rc = -1;
        }
    }
    close(fd);
    return rc;
}

// True if dir_path has an entry spelt byte for byte as leaf. False if it has
// none, or cannot be read (so the name cannot be confirmed).
static bool has_exact_entry(const char *dir_path, const char *leaf) {
    DIR *d = opendir(dir_path);
    if (!d) {
        vtree_log("[copy] opendir FAILED: %s (errno %d: %s)\n", dir_path, errno, strerror(errno));
        return false;
    }
    bool found = false;
    while (!found) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) break;
        found = (strcmp(e->d_name, leaf) == 0);
    }
    if (!found && errno != 0) {
        vtree_log("[copy] readdir FAILED: %s (errno %d: %s)\n", dir_path, errno, strerror(errno));
    }
    closedir(d);
    return found;
}

// Returns 0 on full success, -1 if any file failed
int copy_path(const char* src, const char* dest, PasteProgress *prog) {
    InodePair vis[MAX_VISIT];
    int nvis = 0;
    return copy_path_r(src, dest, vis, &nvis, 0, prog);
}

// As copy_path, but every file and directory is fsynced, and the parent of dest
// too, so a 0 return means the copy is on storage. Used for cross-device moves,
// where the source is deleted afterwards.
int copy_path_durable(const char* src, const char* dest, PasteProgress *prog) {
    InodePair vis[MAX_VISIT];
    int nvis = 0;
    if (copy_path_r(src, dest, vis, &nvis, 1, prog) != 0) return -1;

    char parent[MAX_PATH];
    const char *slash = strrchr(dest, '/');
    if (!slash) {
        copy_str(parent, ".", sizeof(parent));
    } else if (slash == dest) {
        copy_str(parent, "/", sizeof(parent));
    } else {
        size_t n = (size_t)(slash - dest);
        if (n >= sizeof(parent)) {
            vtree_log("[copy] parent path too long: %s\n", dest);
            return -1;
        }
        memcpy(parent, dest, n);
        parent[n] = '\0';
    }
    return fsync_dir(parent);
}

static int copy_path_r(const char *src, const char *dest,
                       InodePair *vis, int *nvis, int durable, PasteProgress *prog) {
    struct stat st;
    if (lstat(src, &st) != 0) {
        vtree_log("[copy] lstat FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
        return -1;
    }

    // Durable mode deletes the source afterwards. If dest is the very same object
    // (one filesystem seen through two mount points), there is nothing to copy
    // and the source must be kept. Checked at every level of the tree. Views that
    // report different device numbers for one object are not detected.
    if (durable) {
        struct stat same;
        if (lstat(dest, &same) == 0 && same.st_dev == st.st_dev && same.st_ino == st.st_ino) {
            vtree_log("[copy] source and destination are the same object, skipping: %s -> %s\n", src, dest);
            return -1;
        }
    }

    // Symlink: recreate without following — prevents cycles and preserves links
    if (S_ISLNK(st.st_mode)) {
        char target[MAX_PATH];
        ssize_t n = readlink(src, target, sizeof(target) - 1);
        if (n < 0) {
            vtree_log("[copy] readlink FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
            return -1;
        }
        target[n] = '\0';
        if (symlink(target, dest) != 0) {
            int e = errno;
            // An ordinary copy that finds the very same link there has nothing
            // left to do.  Not a durable one, after which the source goes.
            char there[MAX_PATH];
            ssize_t m;
            if (e == EEXIST && !durable
                && (m = readlink(dest, there, sizeof(there) - 1)) == n
                && memcmp(there, target, (size_t)n) == 0)
                return 0;
            vtree_log("[copy] symlink FAILED: %s -> %s (errno %d: %s)\n",
                      dest, target, e, strerror(e));
            return -1;
        }
        return 0;
    }

    if (S_ISDIR(st.st_mode)) {
        // Cycle detection: refuse to re-enter a directory inode we've already visited
        for (int i = 0; i < *nvis; i++) {
            if (vis[i].dev == st.st_dev && vis[i].ino == st.st_ino) {
                vtree_log("[copy] cycle detected, skipping: %s\n", src);
                return -1;   // content was not copied, so the copy is incomplete
            }
        }
        if (*nvis < MAX_VISIT) {
            vis[*nvis].dev = st.st_dev;
            vis[*nvis].ino = st.st_ino;
            (*nvis)++;
        }

        vtree_log("[copy] mkdir %s\n", dest);
        if (mkdir(dest, st.st_mode & 07777) != 0) {
            int e = errno;
            struct stat dst;
            // An existing destination is merged into. An ordinary copy follows
            // a symlink to a directory; anything else that is not a directory
            // fails (an empty source would otherwise pass for copied). A durable
            // copy (the source is deleted afterwards) requires a real directory:
            // lstat, so a symlink or a file at dest is a failure.
            if (e != EEXIST ||
                (durable ? lstat(dest, &dst) : stat(dest, &dst)) != 0 ||
                !S_ISDIR(dst.st_mode)) {
                vtree_log("[copy] mkdir FAILED: %s (errno %d: %s)\n", dest, e, strerror(e));
                return -1;
            }
        }

        DIR *dir = opendir(src);
        if (!dir) {
            vtree_log("[copy] opendir FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
            return -1;
        }
        struct dirent *e;
        int err = 0;
        for (;;) {
            errno = 0;
            e = readdir(dir);
            if (!e) {
                if (errno != 0) {
                    vtree_log("[copy] readdir FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
                    err = -1;
                }
                break;
            }
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            if (prog->abort_requested) { err = -1; break; }
            if (strlen(src) + strlen(e->d_name) + 2 >= MAX_PATH) {
                vtree_log("[copy] path too long, skipping: %s/%s\n", src, e->d_name);
                err = -1;
                continue;
            }
            char s_sub[MAX_PATH], d_sub[MAX_PATH];
            join_path(s_sub, src,  e->d_name);
            join_path(d_sub, dest, e->d_name);
            // Durable mode only (the source is deleted afterwards): never write
            // or merge through a name that resolves to some other entry (case
            // folding, FAT trailing dots). The top-level item is not checked;
            // the user was asked about that one.
            struct stat there;
            if (durable && lstat(d_sub, &there) == 0 && !has_exact_entry(dest, e->d_name)) {
                vtree_log("[copy] name collides with a differently named entry, not written: %s\n", d_sub);
                err = -1;
                continue;
            }
            if (copy_path_r(s_sub, d_sub, vis, nvis, durable, prog) != 0) {
                err = -1;
                continue;
            }
            // FAT drops trailing dots, storing "a." as "a", which a later
            // sibling "a" would match exactly and replace. Confirm the name.
            if (durable && e->d_name[strlen(e->d_name) - 1] == '.'
                        && !has_exact_entry(dest, e->d_name)) {
                vtree_log("[copy] name not stored as written: %s\n", d_sub);
                err = -1;
            }
        }
        closedir(dir);

        // Restore dir timestamps after all children are written.  Only on a
        // folder: dest may be a symlink to a file, whose times are not ours.
        struct timespec times[2] = { st.st_atim, st.st_mtim };
        struct stat made;
        if (stat(dest, &made) == 0 && S_ISDIR(made.st_mode))
            utimensat(AT_FDCWD, dest, times, 0);
        // Durable mode: flush the new names in this directory
        if (durable && err == 0 && fsync_dir(dest) != 0) err = -1;
        return err;
    }

    // Regular file (or other non-dir, non-link types)
    vtree_log("[copy] %s -> %s\n", src, dest);
    {
        // Display as "rootdir/relative/path" if src is inside prog->copy_root,
        // otherwise just the basename (single-file copy)
        size_t root_len = strlen(prog->copy_root);
        if (root_len > 0 && strncmp(src, prog->copy_root, root_len) == 0
                         && src[root_len] == '/') {
            const char *root_bn = strrchr(prog->copy_root, '/');
            root_bn = root_bn ? root_bn + 1 : prog->copy_root;
            snprintf(prog->name, MAX_PATH, "%s/%s", root_bn, src + root_len + 1);
        } else {
            const char *bn = strrchr(src, '/');
            copy_str(prog->name, bn ? bn + 1 : src, MAX_PATH);
        }
    }

    // Build temp path for atomic write; on success we rename into place.
    // mkstemp picks a name that does not exist yet, so no file or symlink already
    // in the destination folder is overwritten or written through.
    char tmp[MAX_PATH];
    if (snprintf(tmp, sizeof(tmp), "%s.vtXXXXXX", dest) >= (int)sizeof(tmp)) {
        vtree_log("[copy] temp path too long: %s\n", dest);
        return -1;
    }

    FILE *fs = fopen(src, "rb");
    if (!fs) {
        vtree_log("[copy] fopen FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
        return -1;
    }
    struct stat src_stat;
    if (fstat(fileno(fs), &src_stat) != 0) {
        vtree_log("[copy] fstat FAILED: %s (errno %d: %s)\n", src, errno, strerror(errno));
        fclose(fs);
        return -1;
    }

    // Created with mode 0600; the source's mode is applied below
    int tfd = mkstemp(tmp);
    if (tfd < 0) {
        vtree_log("[copy] mkstemp FAILED for: %s (errno %d: %s)\n", dest, errno, strerror(errno));
        fclose(fs);
        return -1;
    }
    FILE *fd = fdopen(tfd, "wb");
    if (!fd) {
        vtree_log("[copy] fdopen FAILED: %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        close(tfd);
        unlink(tmp);
        fclose(fs);
        return -1;
    }

    int err = copy_file_data(fs, fd, src_stat.st_size, prog);
    if (err != 0 && !prog->abort_requested)   // errno: before anything else sets it
        vtree_log("[copy] data copy FAILED: %s -> %s (errno %d: %s)\n",
                  src, dest, errno, strerror(errno));
    fclose(fs);
    if (durable && err == 0) {
        // Flush stdio buffers (reports deferred write errors), set mode/times on
        // the descriptor so they are covered by the fsync, then force to storage.
        if (fflush(fd) != 0) {
            vtree_log("[copy] fflush FAILED: %s (errno %d: %s)\n", tmp, errno, strerror(errno));
            err = -1;
        } else {
            (void)fchmod(fileno(fd), src_stat.st_mode & 07777);
            struct timespec ft[2] = { src_stat.st_atim, src_stat.st_mtim };
            (void)futimens(fileno(fd), ft);
            if (fsync(fileno(fd)) != 0) {
                vtree_log("[copy] fsync FAILED: %s (errno %d: %s)\n", tmp, errno, strerror(errno));
                err = -1;
            }
        }
    }
    if (fclose(fd) != 0) {
        vtree_log("[copy] fclose FAILED: %s (errno %d: %s)\n", tmp, errno, strerror(errno));
        err = -1;
    }

    if (err != 0) {
        unlink(tmp);
        return -1;
    }

    // Restore permissions and timestamps before moving into place
    chmod(tmp, src_stat.st_mode & 07777);
    struct timespec times[2] = { src_stat.st_atim, src_stat.st_mtim };
    utimensat(AT_FDCWD, tmp, times, 0);

    if (rename(tmp, dest) != 0) {
        vtree_log("[copy] rename FAILED: %s -> %s (errno %d: %s)\n",
                  tmp, dest, errno, strerror(errno));
        unlink(tmp);
        return -1;
    }
    prog->files_done++;
    return 0;
}

bool fs_supports_symlinks(const char *path) {
    struct statfs sfs;
    if (statfs(path, &sfs) != 0) return true;  // assume yes on error
    switch ((unsigned long)sfs.f_type) {
        case 0x4D44UL:       // MSDOS_SUPER_MAGIC  — FAT12/FAT16/FAT32/vFAT
        case 0x2011BAB0UL:   // EXFAT_SUPER_MAGIC  — exFAT (kernel driver)
        case 0x65735546UL:   // FUSEBLK_SUPER_MAGIC — FUSE block (fuse-exfat, NTFS-3g, etc.)
            return false;
        default:
            return true;
    }
}

int delete_path(const char* path) {
    struct stat st;
    // lstat: don't follow symlinks — a symlink to a dir must be unlinked, not recursed into
    if (lstat(path, &st) != 0) {
        vtree_log("[delete] lstat FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        return -1;
    }

    if (S_ISDIR(st.st_mode)) {
        DIR* dir = opendir(path);
        if (!dir) {
            vtree_log("[delete] opendir FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
            return -1;
        }
        struct dirent* e;
        while ((e = readdir(dir))) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            char sub[MAX_PATH];
            join_path(sub, path, e->d_name);
            delete_path(sub);
        }
        closedir(dir);
        vtree_log("[delete] rmdir %s\n", path);
        int r = rmdir(path);
        if (r != 0) vtree_log("[delete] rmdir FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        return r;
    }

    // Files and symlinks: unlink removes both
    vtree_log("[delete] unlink %s\n", path);
    int r = unlink(path);
    if (r != 0) vtree_log("[delete] unlink FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
    return r;
}
