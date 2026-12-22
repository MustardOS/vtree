// diskinfo.c — disk information modal and directory-size scan
#include "diskinfo.h"
#include "fileop.h"
#include "icons.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <pthread.h>

#define DISKINFO_MAX_LINES 96
#define DISKINFO_DEPTH_MAX 16
// Scan result cache keyed by path
#define DISKINFO_CACHE_MAX 6
typedef struct {
    char path[256];
    char lines[DISKINFO_MAX_LINES][128];
    int  bar_pct[DISKINFO_MAX_LINES];
    int  line_count;
    char dir_paths[48][256];
    int  dir_count;
    bool valid;
} DiskinfoCacheEntry;

struct DiskinfoState {
    bool active;                                    // modal shown

    char lines[DISKINFO_MAX_LINES][128];
    int  bar_pct[DISKINFO_MAX_LINES];               // -1 = text line, 0-100 = draw bar
    int  line_count;
    int  scroll;
    int  visible;
    // Drill-down state
    int  mode;                                      // 0 = partition list, 1 = drill-down
    int  sel_part;                                  // highlighted partition index (mode 0)
    int  sel_dir;                                   // highlighted directory entry index (mode 1)
    char drillpath[256];                            // current drill-down path
    char pathstack[DISKINFO_DEPTH_MAX][256];
    int  depth;
    int  part_lines[48];                            // line index of each partition's header line
    int  part_count;                                // number of partitions
    char dir_paths[48][256];                        // full paths of directory entries in drill-down
    int  dir_count;                                 // number of directory entries in drill-down
    // Parallel stacks: save cursor/scroll position at each depth level
    int  selstack[DISKINFO_DEPTH_MAX];
    int  scrollstack[DISKINFO_DEPTH_MAX];

    DiskinfoCacheEntry cache[DISKINFO_CACHE_MAX];
    int  cache_next;                                // round-robin write pointer

    // Background scan thread.  It reads scan_for_path and writes the scan_*
    // results and flags; nothing else here.
    pthread_t       scan_tid;
    bool            scan_joinable;  // main thread only: scan_tid needs a join
    volatile bool   scanning;
    volatile bool   scan_abort;
    volatile bool   scan_ready;
    char scan_for_path[256];
    char scan_lines[DISKINFO_MAX_LINES][128];
    int  scan_bar_pct[DISKINFO_MAX_LINES];
    int  scan_line_count;
    char scan_dir_paths[48][256];
    int  scan_dir_count;
};

// ---------------------------------------------------------------------------
// Disk info — data collection
// ---------------------------------------------------------------------------
static void diskinfo_abort_scan(DiskinfoState *d); // forward declaration

static void populate_diskinfo(DiskinfoState *d) {
    diskinfo_abort_scan(d);  // cancel any in-progress drill scan
    d->line_count = 0;
    d->scroll     = 0;
    d->mode       = 0;
    d->depth      = 0;
    d->sel_part   = 0;
    d->sel_dir    = 0;
    d->part_count = 0;
    for (int i = 0; i < DISKINFO_MAX_LINES; i++) d->bar_pct[i] = -1;

    FILE *f = fopen("/proc/mounts", "r");
    if (!f) {
        snprintf(d->lines[d->line_count++], 128, "%s", tr("DiskInfo_NoPartitions"));
        return;
    }

    // Track seen devices to skip duplicates (bind mounts, etc.)
    dev_t seen_devs[64];
    int   seen_count = 0;

    char dev_field[256], mnt[256], fstype[64], opts[256];
    int  freq, passno;
    while (fscanf(f, "%255s %255s %63s %255s %d %d",
                  dev_field, mnt, fstype, opts, &freq, &passno) == 6) {
        // Skip virtual/memory filesystems
        if (strcmp(fstype, "tmpfs") == 0 || strcmp(fstype, "devtmpfs") == 0) continue;

        struct statvfs sv;
        if (statvfs(mnt, &sv) != 0) continue;
        if (sv.f_blocks == 0) continue;   // pseudo-filesystem

        // Deduplicate by device number
        struct stat st;
        if (stat(mnt, &st) != 0) continue;
        bool already_seen = false;
        for (int i = 0; i < seen_count; i++) {
            if (seen_devs[i] == st.st_dev) { already_seen = true; break; }
        }
        if (already_seen) continue;
        if (seen_count < 64) seen_devs[seen_count++] = st.st_dev;

        unsigned long long total = (unsigned long long)sv.f_blocks * sv.f_frsize;
        unsigned long long avail = (unsigned long long)sv.f_bavail * sv.f_frsize;
        unsigned long long used  = total > avail ? total - avail : 0;
        int pct = total > 0 ? (int)(used * 100ULL / total) : 0;

        char sz_total[16], sz_free[16];
        format_size((long long)total, sz_total);
        format_size((long long)avail, sz_free);

        if (d->line_count + 4 > DISKINFO_MAX_LINES) break;
        if (d->part_count < 48)
            d->part_lines[d->part_count++] = d->line_count;
        snprintf(d->lines[d->line_count++], 128, "%s  [%s]", mnt, fstype);
        snprintf(d->lines[d->line_count++], 128, "  Total: %s   Free: %s   Used: %d%%",
                 sz_total, sz_free, pct);
        d->bar_pct[d->line_count] = pct;
        d->lines[d->line_count++][0] = '\0';  // bar line (rendered as rect)
        d->lines[d->line_count++][0] = '\0';  // blank separator
    }
    fclose(f);

    if (d->line_count == 0)
        snprintf(d->lines[d->line_count++], 128, "%s", tr("DiskInfo_NoPartitions"));
}

// ---------------------------------------------------------------------------
// In-process directory-size walk — replaces the old "du -d 1 | sort" popen,
// which interpolated on-disk directory names straight into a shell command
// (a command-injection vector: a dir named `$(reboot)` would have executed).
// Sums actual disk usage (st_blocks * 512, matching du), stays on a single
// filesystem (du -x semantics), and never follows symlinks. Traversal uses
// openat/fstatat against directory fds so the kernel never re-resolves a full
// path per entry — the cheapest walk on slow handheld IO. scan_abort is polled
// in every readdir loop so cancellation stays instant.
// ---------------------------------------------------------------------------

// Recursively total disk usage of an already-open directory fd, INCLUDING the
// directory inode's own blocks. Takes ownership of dfd (always closes it).
// dev pins the walk to one filesystem.
static long long diskinfo_dir_blocks(const DiskinfoState *d, int dfd, dev_t dev) {
    struct stat ds;
    long long total = 0;
    if (fstat(dfd, &ds) == 0) total += (long long)ds.st_blocks * 512;

    DIR *dir = fdopendir(dfd);        // takes ownership of dfd
    if (!dir) { close(dfd); return total; }

    int fd = dirfd(dir);
    struct dirent *e;
    while (!d->scan_abort && (e = readdir(dir))) {
        const char *n = e->d_name;
        if (n[0] == '.' && (n[1] == '\0' || (n[1] == '.' && n[2] == '\0'))) continue;

        struct stat st;
        if (fstatat(fd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (st.st_dev != dev) continue;            // du -x: don't cross mounts

        if (S_ISDIR(st.st_mode)) {
            int sub = openat(fd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub >= 0) total += diskinfo_dir_blocks(d, sub, dev);   // recurses, closes sub
            else          total += (long long)st.st_blocks * 512;      // unreadable: count inode
        } else {
            total += (long long)st.st_blocks * 512;                    // file/symlink/etc.
        }
    }
    closedir(dir);                     // closes the underlying fd
    return total;
}

// Immediate-child directories, sorted biggest-first for the drill display.
#define DISKINFO_MAX_CHILDREN 1024
typedef struct { char path[256]; long long bytes; } DiskinfoChild;

static int diskinfo_child_cmp(const void *a, const void *b) {
    long long da = ((const DiskinfoChild *)a)->bytes;
    long long db = ((const DiskinfoChild *)b)->bytes;
    return (db > da) - (db < da);      // descending by size
}

// arg is the DiskinfoState, which outlives the thread: diskinfo_shutdown()
// joins before freeing it.
static void *diskinfo_scan_fn(void *arg) {
    DiskinfoState *d = arg;

    int  lc = 0, dc = 0;
    char sl[DISKINFO_MAX_LINES][128];
    int  sb[DISKINFO_MAX_LINES];
    char sdp[48][256];
    for (int i = 0; i < DISKINFO_MAX_LINES; i++) sb[i] = -1;

    DiskinfoChild *kids = malloc(sizeof(DiskinfoChild) * DISKINFO_MAX_CHILDREN);
    int       nkids        = 0;
    long long parent_bytes = 0;

    int tfd = open(d->scan_for_path,
                   O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat ts;
    if (!kids || tfd < 0 || fstat(tfd, &ts) != 0) {
        if (tfd >= 0) close(tfd);
        snprintf(sl[lc++], 128, "  (scan failed)");
    } else {
        dev_t dev    = ts.st_dev;
        parent_bytes = (long long)ts.st_blocks * 512;   // the scanned dir's own inode

        DIR *dir = fdopendir(tfd);        // takes ownership of tfd
        if (!dir) {
            close(tfd);
            snprintf(sl[lc++], 128, "  (scan failed)");
        } else {
            int fd = dirfd(dir);
            struct dirent *e;
            while (!d->scan_abort && (e = readdir(dir))) {
                const char *n = e->d_name;
                if (n[0] == '.' && (n[1] == '\0' || (n[1] == '.' && n[2] == '\0'))) continue;

                struct stat st;
                if (fstatat(fd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
                if (st.st_dev != dev) continue;           // du -x

                if (S_ISDIR(st.st_mode)) {
                    long long ct;
                    int sub = openat(fd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                    if (sub >= 0) ct = diskinfo_dir_blocks(d, sub, dev);
                    else          ct = (long long)st.st_blocks * 512;
                    parent_bytes += ct;
                    if (nkids < DISKINFO_MAX_CHILDREN) {
                        // Full child path — join_path semantics, bounded to 256
                        if (strcmp(d->scan_for_path, "/") == 0)
                            snprintf(kids[nkids].path, sizeof(kids[nkids].path), "/%s", n);
                        else
                            snprintf(kids[nkids].path, sizeof(kids[nkids].path), "%s/%s",
                                     d->scan_for_path, n);
                        kids[nkids].bytes = ct;
                        nkids++;
                    }
                } else {
                    parent_bytes += (long long)st.st_blocks * 512;   // loose file
                }
            }
            closedir(dir);

            if (!d->scan_abort) {
                qsort(kids, nkids, sizeof(DiskinfoChild), diskinfo_child_cmp);
                for (int i = 0; i < nkids && lc + 2 < DISKINFO_MAX_LINES && dc < 48; i++) {
                    const char *dname = strrchr(kids[i].path, '/');
                    dname = dname ? dname + 1 : kids[i].path;
                    char sizestr[16];
                    format_size(kids[i].bytes, sizestr);
                    snprintf(sl[lc++], 128, "  %-26s %s", dname, sizestr);
                    int pct = (parent_bytes > 0) ? (int)(kids[i].bytes * 100 / parent_bytes) : 0;
                    sb[lc] = pct;
                    sl[lc++][0] = '\0';
                    copy_str(sdp[dc], kids[i].path, sizeof(sdp[dc]));
                    dc++;
                }
                if (lc == 0)
                    snprintf(sl[lc++], 128, "  (no subdirectories)");
            }
        }
    }

    free(kids);

    if (!d->scan_abort) {
        memcpy(d->scan_lines,     sl,  sizeof(sl));
        memcpy(d->scan_bar_pct,   sb,  sizeof(sb));
        memcpy(d->scan_dir_paths, sdp, sizeof(sdp));
        d->scan_line_count = lc;
        d->scan_dir_count  = dc;
        d->scan_ready = true;
    }
    d->scanning = false;
    return NULL;
}

// Join any uncollected scan thread, running or finished, and discard its results.
static void diskinfo_abort_scan(DiskinfoState *d) {
    if (d->scan_joinable) {
        d->scan_abort = true;
        pthread_join(d->scan_tid, NULL);
        d->scan_joinable = false;
    }
    d->scanning   = false;
    d->scan_ready = false;
    d->scan_abort = false;
}

static void diskinfo_cache_clear(DiskinfoState *d) {
    for (int i = 0; i < DISKINFO_CACHE_MAX; i++) d->cache[i].valid = false;
    d->cache_next = 0;
}

static int diskinfo_cache_find(const DiskinfoState *d, const char *path) {
    for (int i = 0; i < DISKINFO_CACHE_MAX; i++)
        if (d->cache[i].valid && strcmp(d->cache[i].path, path) == 0)
            return i;
    return -1;
}

static void diskinfo_cache_store(DiskinfoState *d, const char *path) {
    int slot = diskinfo_cache_find(d, path);  // update existing if present
    if (slot < 0) {
        slot = d->cache_next;
        d->cache_next = (d->cache_next + 1) % DISKINFO_CACHE_MAX;
    }
    copy_str(d->cache[slot].path, path, sizeof(d->cache[slot].path));
    memcpy(d->cache[slot].lines,     d->lines,    sizeof(d->lines));
    memcpy(d->cache[slot].bar_pct,   d->bar_pct,  sizeof(d->bar_pct));
    d->cache[slot].line_count = d->line_count;
    memcpy(d->cache[slot].dir_paths, d->dir_paths, sizeof(d->dir_paths));
    d->cache[slot].dir_count  = d->dir_count;
    d->cache[slot].valid      = true;
}

static bool diskinfo_cache_restore(DiskinfoState *d, const char *path) {
    int idx = diskinfo_cache_find(d, path);
    if (idx < 0) return false;
    memcpy(d->lines,     d->cache[idx].lines,     sizeof(d->lines));
    memcpy(d->bar_pct,   d->cache[idx].bar_pct,   sizeof(d->bar_pct));
    memcpy(d->dir_paths, d->cache[idx].dir_paths, sizeof(d->dir_paths));
    d->line_count = d->cache[idx].line_count;
    d->dir_count  = d->cache[idx].dir_count;
    return true;
}

static void populate_diskinfo_drill(DiskinfoState *d, const char *path) {
    diskinfo_abort_scan(d);
    d->line_count = 0;
    d->scroll     = 0;
    d->sel_dir    = 0;
    d->dir_count  = 0;
    for (int i = 0; i < DISKINFO_MAX_LINES; i++) d->bar_pct[i] = -1;

    if (diskinfo_cache_restore(d, path)) return;  // instant if cached

    copy_str(d->scan_for_path, path, sizeof(d->scan_for_path));
    d->scan_ready = false;
    d->scan_abort = false;
    d->scanning   = true;
    int err = pthread_create(&d->scan_tid, NULL, diskinfo_scan_fn, d);
    if (err != 0) {
        // No thread: show the failure here, uncached so a revisit tries again.
        d->scanning = false;
        fprintf(stderr, "vtree: cannot start disk scan: %s\n", strerror(err));
        snprintf(d->lines[d->line_count++], 128, "  (scan failed)");
        return;
    }
    d->scan_joinable = true;
}

// ---------------------------------------------------------------------------
// Lifetime and input
// ---------------------------------------------------------------------------
bool diskinfo_init(AppContext *ctx) {
    ctx->diskinfo = calloc(1, sizeof(*ctx->diskinfo));
    return ctx->diskinfo != NULL;
}

void diskinfo_shutdown(AppContext *ctx) {
    DiskinfoState *d = ctx->diskinfo;
    if (!d) return;
    diskinfo_abort_scan(d);
    free(d);
    ctx->diskinfo = NULL;
}

void diskinfo_open(AppContext *ctx) {
    DiskinfoState *d = ctx->diskinfo;
    diskinfo_cache_clear(d);
    populate_diskinfo(d);
    d->active = true;
}

bool diskinfo_is_active(AppContext *ctx) {
    return ctx->diskinfo->active;
}

bool diskinfo_results_ready(AppContext *ctx) {
    return ctx->diskinfo->active && ctx->diskinfo->scan_ready;
}

// The modal's layout for the lines now held, and, from it, how many lines are visible (d->visible).
// The draw and the input handler both call this, so the scrolling rules always see the current
// number (not the last frame's).  The box is a wide body modal (the screen less len(80)); its body
// is as many lines as the screen allows, at least one; the scanning label keeps room for four.
static void disk_modal(AppContext *ctx, DiskinfoState *d, FlatModal *mod) {
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const int want_lines = SDL_max(SDL_max(d->line_count, d->scanning ? 4 : 0), 1);
    const FlatModalSpec spec = { .view_w = ctx->render.view_w, .view_h = ctx->render.view_h, .foot_h = ui_footer_bar_h(ctx),
                                 .min_w = ctx->render.view_w - ui_len(ctx, 80), .content_w = 0,
                                 // (Close / Cancel stays on a short screen: the title and the body give way first)
                                 .has_title = true, .has_hint = true, .protect_hint = true, .body_lines = want_lines };
    flat_modal_layout(&fm, &spec, mod);
    d->visible = SDL_max(mod->body_lines_shown, 1);
}

void diskinfo_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    DiskinfoState *d = ctx->diskinfo;
    FlatModal layout;
    disk_modal(ctx, d, &layout);       // d->visible for the current lines

    if (btn == ctx->config.cfg.k_menu || btn == ctx->config.cfg.k_menu2) {
        diskinfo_abort_scan(d);
        d->active = false;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        if (d->mode == 0) {
            if (d->sel_part > 0) {
                d->sel_part--;
                // Scroll to keep selection visible
                int sel_line = d->part_lines[d->sel_part];
                if (sel_line < d->scroll)
                    d->scroll = sel_line;
            }
        } else {
            if (d->sel_dir > 0) {
                d->sel_dir--;
                int sel_line = d->sel_dir * 2;
                if (sel_line < d->scroll)
                    d->scroll = sel_line;
            }
        }
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        if (d->mode == 0) {
            if (d->sel_part < d->part_count - 1) {
                d->sel_part++;
                // Scroll to keep selection visible
                int sel_line = d->part_lines[d->sel_part];
                int max_s = d->line_count - d->visible;
                if (max_s < 0) max_s = 0;
                if (sel_line >= d->scroll + d->visible)
                    d->scroll = sel_line - d->visible + 1;
                if (d->scroll > max_s) d->scroll = max_s;
            }
        } else {
            if (d->sel_dir < d->dir_count - 1) {
                d->sel_dir++;
                int sel_line = d->sel_dir * 2;
                int max_s = d->line_count - d->visible;
                if (max_s < 0) max_s = 0;
                if (sel_line >= d->scroll + d->visible)
                    d->scroll = sel_line - d->visible + 1;
                if (d->scroll > max_s) d->scroll = max_s;
            }
        }
    } else if (btn == ctx->config.cfg.k_confirm && !d->scanning) {
        if (d->mode == 0 && d->part_count > 0) {
            // Extract mount path from header line: "PATH  [fstype]"
            char mount[256];
            copy_str(mount, d->lines[d->part_lines[d->sel_part]], sizeof(mount));
            char *sp = strchr(mount, ' ');
            if (sp) *sp = '\0';
            copy_str(d->drillpath, mount, sizeof(d->drillpath));
            d->mode  = 1;
            d->depth = 0;
            populate_diskinfo_drill(d, d->drillpath);
        } else if (d->mode == 1 && d->sel_dir < d->dir_count) {
            // Drill into selected subdirectory — save position first
            if (d->depth < DISKINFO_DEPTH_MAX) {
                copy_str(d->pathstack[d->depth], d->drillpath, sizeof(d->pathstack[d->depth]));
                d->selstack[d->depth]    = d->sel_dir;
                d->scrollstack[d->depth] = d->scroll;
                d->depth++;
            }
            copy_str(d->drillpath,
                     d->dir_paths[d->sel_dir], sizeof(d->drillpath));
            populate_diskinfo_drill(d, d->drillpath);
        }
    } else if (btn == ctx->config.cfg.k_back) {
        if (d->scanning) {
            // Cancel scan and return to partition list
            diskinfo_abort_scan(d);
            populate_diskinfo(d);
        } else if (d->depth > 0) {
            // Go up one directory level — restore saved position
            d->depth--;
            copy_str(d->drillpath,
                     d->pathstack[d->depth], sizeof(d->drillpath));
            populate_diskinfo_drill(d, d->drillpath);
            d->sel_dir = d->selstack[d->depth];
            d->scroll  = d->scrollstack[d->depth];
        } else if (d->mode == 1) {
            // Return to partition list
            populate_diskinfo(d);
        } else {
            d->active = false;
        }
    } else if (!d->scanning) {
        d->active = false;
    }
}

// ---------------------------------------------------------------------------
// Disk info modal
// ---------------------------------------------------------------------------
void diskinfo_draw(AppContext *ctx) {
    DiskinfoState *d = ctx->diskinfo;

    // Swap in scan results when the background thread has finished
    if (d->scan_ready) {
        pthread_join(d->scan_tid, NULL);  // ensures memory visibility
        d->scan_joinable = false;
        memcpy(d->lines,    d->scan_lines,    sizeof(d->scan_lines));
        memcpy(d->bar_pct,  d->scan_bar_pct,   sizeof(d->scan_bar_pct));
        memcpy(d->dir_paths, d->scan_dir_paths, sizeof(d->scan_dir_paths));
        d->line_count = d->scan_line_count;
        d->dir_count  = d->scan_dir_count;
        d->scan_ready = false;
        diskinfo_cache_store(d, d->scan_for_path);  // cache so back-nav is instant
    }

    const FlatPalette *P = ui_flat_palette(ctx);
    FlatMetrics fm;
    ui_flat_metrics(ctx, &fm);
    const int lh = fm.line_h;

    const char *header_text = (d->mode == 1) ? d->drillpath : tr("DiskInfo_Title");
    char header[TEXT_FIT_SRC_LEN];
    // (the breadcrumb is shown with its end kept, so a long one is cut at its start)
    if (d->mode == 1) text_fit_sanitise_tail(header_text, header, sizeof(header));
    else              text_fit_sanitise(header_text, header, sizeof(header));
    const int isz = ui_len(ctx, 24);
    SDL_Texture *disk_icon = icons_get(ICON_DISKINFO);
    const int indent = disk_icon ? isz + ui_len(ctx, 6) : 0;
    FlatModal mod;
    disk_modal(ctx, d, &mod);
    const int show = SDL_min(d->line_count, d->visible);

    // Clamp scroll
    int max_scroll = d->line_count - d->visible;
    if (max_scroll < 0) max_scroll = 0;
    if (d->scroll > max_scroll) d->scroll = max_scroll;

    ui_flat_backdrop(ctx);
    ui_flat_modal_frame(ctx, &mod, NULL);

    // Header: icon + title (or breadcrumb in drill-down mode, whose end is the interesting part)
    if (mod.title.w > 0 && mod.title.h > 0) {
        if (disk_icon) {
            const int s = SDL_min(isz, mod.title.h);
            SDL_Rect ir = { mod.title.x, mod.title.y + (mod.title.h - s) / 2, s, s };
            ui_draw_icon_tinted(ctx, disk_icon, &ir, P->modal_dim, 255);
        }
        if (ctx->render.font_header) {
            char fit[TEXT_FIT_OUT_LEN];
            ui_fit_text(ctx, ctx->render.font_header, header, SDL_max(0, mod.title.w - indent), d->mode == 1, fit);
            draw_txt(ctx->render.font_header, fit, mod.title.x + indent,
                     ui_text_y(ctx->render.font_header, ctx->render.ui.font_px[UI_FONT_HEADER], mod.title.y, mod.title.h),
                     P->modal_text);
        }
    }

    // Body: scrollable lines
    const int body_top = mod.body.y;
    int ty = body_top;
    const int text_x = mod.body.x;

    // Compute selection group rectangle (all rows of the selected entry)
    int grp_li = -1, grp_rows = 0;
    if (!d->scanning) {
        if (d->mode == 0 && d->part_count > 0) {
            grp_li   = d->part_lines[d->sel_part];
            grp_rows = 3;  // header + stats + bar
        } else if (d->mode == 1 && d->dir_count > 0) {
            grp_li   = d->sel_dir * 2;
            grp_rows = 2;  // name + bar
        }
    }
    // (a view too short for even one body line draws no body at all: d->visible is kept at 1 for the scrolling code)
    if (grp_li >= 0 && mod.body_lines_shown > 0) {
        int gv0 = grp_li - d->scroll;
        int gv1 = gv0 + grp_rows - 1;
        if (gv1 >= 0 && gv0 < d->visible) {
            int cv0 = gv0 < 0 ? 0 : gv0;
            int cv1 = gv1 >= d->visible ? d->visible - 1 : gv1;
            // The selected group: the selection fill across the box's inner width and the accent
            // bar at its left, drawn before the lines so they are on top
            SDL_Rect grp = { mod.box.x + fm.edge, body_top + cv0 * lh, mod.box.w - 2 * fm.edge, (cv1 - cv0 + 1) * lh };
            SDL_SetRenderDrawColor(ctx->render.renderer, P->modal_sel_fill.r, P->modal_sel_fill.g, P->modal_sel_fill.b, 255);
            SDL_RenderFillRect(ctx->render.renderer, &grp);
            SDL_Rect gbar = { grp.x, grp.y, SDL_min(fm.bar_w, grp.w), grp.h };
            SDL_SetRenderDrawColor(ctx->render.renderer, P->modal_sel_accent.r, P->modal_sel_accent.g, P->modal_sel_accent.b, 255);
            SDL_RenderFillRect(ctx->render.renderer, &gbar);
        }
    }

    if (mod.body_lines_shown == 0) {
        // nothing to draw
    } else if (!d->scanning) {
        for (int i = 0; i < show; i++) {
            int li = i + d->scroll;
            if (li >= d->line_count) break;
            // Determine if this text line is the currently selected item
            bool is_selected = false;
            if (d->bar_pct[li] < 0) {
                if (d->mode == 0 && d->part_count > 0 &&
                        li == d->part_lines[d->sel_part])
                    is_selected = true;
                else if (d->mode == 1 && d->dir_count > 0 &&
                         li == d->sel_dir * 2)
                    is_selected = true;
            }
            if (d->bar_pct[li] >= 0) {
                // A usage bar: rounded, inset a little from the text
                const int bh = SDL_max(ui_len(ctx, 8), 2);
                const int bin = ui_len(ctx, 4);
                SDL_Rect track = { text_x + bin, ty + (lh - bh) / 2, SDL_max(0, mod.body.w - 2 * bin), bh };
                ui_flat_progress(ctx, &track, d->bar_pct[li], 100);
            } else {
                // (a display copy: control bytes in a name show as '?')
                char shown[TEXT_FIT_SRC_LEN], fit[TEXT_FIT_OUT_LEN];
                text_fit_sanitise(d->lines[li], shown, sizeof(shown));
                const SDL_Color c = is_selected ? P->modal_sel_text : (d->lines[li][0] == ' ') ? P->modal_dim : P->modal_text;
                if (ctx->render.font_menu) {
                    ui_fit_text(ctx, ctx->render.font_menu, shown, mod.body.w, false, fit);
                    draw_txt(ctx->render.font_menu, fit, text_x,
                             ui_text_y(ctx->render.font_menu, ctx->render.ui.font_px[UI_FONT_MENU], ty, lh), c);
                }
            }
            ty += lh;
        }
        // More lines than fit: a scrollbar in the right padding of the body
        if (d->line_count > d->visible) {
            SDL_Rect col = { mod.box.x + fm.edge, body_top, mod.box.w - 2 * fm.edge, d->visible * lh };
            ui_flat_scrollbar(ctx, &col, d->line_count, d->visible, d->scroll);
        }
    } else {
        static const char *dots[] = {"", ".", "..", "..."};
        char scan_body[64];
        snprintf(scan_body, sizeof(scan_body), tr("DiskInfo_ScanBody"),
                 dots[(SDL_GetTicks() / 400) % 4]);
        ui_flat_body_line(ctx, &mod, 0, scan_body, P->modal_dim);
    }

    // Footer
    // While a scan runs: Cancel (the Back button, which diskinfo_handle_button reads to stop it).  Otherwise: Close
    // (the Menu button, which closes it at any time).  Navigation is not hinted
    const HintSpec hs = d->scanning
        ? (HintSpec){ tr("Hint_Prog_Cancel"), NULL, { HINT_PROT_PROG_CANCEL, false, false }, false }
        : (HintSpec){ tr("Hint_Disk_Close"), NULL, { HINT_PROT_DISK_CLOSE, false, false }, false };
    ui_flat_hints(ctx, &mod, &hs);

    SDL_RenderSetClipRect(ctx->render.renderer, NULL);
}
