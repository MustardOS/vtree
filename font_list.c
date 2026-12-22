// font_list.c — finding the font files (see font_list.h)
#define _XOPEN_SOURCE 700    // realpath
#include "font_list.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

// A font file found under the system directory, before duplicates are removed
typedef struct {
    char *rel;           // path below the system directory
    dev_t dev;
    ino_t ino;
    bool  linked;        // reached through a symbolic link
} Candidate;

typedef struct {
    char *rel;           // "" for the root
    int   depth;
    bool  linked;
} Dir;

typedef struct { dev_t dev; ino_t ino; } DirId;

typedef struct {
    Candidate *files;
    int        nfiles, files_cap;
    Dir       *dirs;     // directories reached without a link, read first
    int        ndirs, dirs_cap;
    Dir       *links;    // directories reached through a link
    int        nlinks, links_cap;
    DirId      seen[FONT_SCAN_DIRS];
    int        nseen;
} Walk;

// The array with room for one more element, moved perhaps; the caller stores it.
// NULL without memory, the old array and capacity unchanged.
static void *grow(void *array, int count, int *capacity, size_t size) {
    if (count < *capacity) return array;
    const int next = *capacity ? *capacity * 2 : 32;
    void *p = realloc(array, (size_t)next * size);
    if (p) *capacity = next;
    return p;
}

static bool has_font_ext(const char *name) {
    const size_t n = strlen(name);
    return n > 4 && (strcasecmp(name + n - 4, ".ttf") == 0 || strcasecmp(name + n - 4, ".otf") == 0);
}

const char *font_list_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool font_list_dir_exists(const char *dir) {
    struct stat st;
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
}

// "a/b", or "b" when a is empty, in out.  False if it does not fit.
static bool join(char *out, size_t cap, const char *a, const char *b) {
    const int n = snprintf(out, cap, "%s%s%s", a, a[0] ? "/" : "", b);
    return n >= 0 && (size_t)n < cap;
}

// Whether two regular files hold the same bytes.  Sizes are compared before
// anything is read.  False if either cannot be read.
static bool same_content(const char *a, const char *b) {
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0) return false;
    if (!S_ISREG(sa.st_mode) || !S_ISREG(sb.st_mode) || sa.st_size != sb.st_size) return false;

    FILE *fa = fopen(a, "rb");
    if (!fa) return false;
    FILE *fb = fopen(b, "rb");
    if (!fb) { fclose(fa); return false; }

    bool same = true;
    char x[4096], y[4096];
    size_t n;
    do {
        n = fread(x, 1, sizeof(x), fa);
        same = fread(y, 1, sizeof(y), fb) == n && memcmp(x, y, n) == 0;
    } while (same && n == sizeof(x));
    if (ferror(fa) || ferror(fb)) same = false;

    fclose(fa);
    fclose(fb);
    return same;
}

// The local entry that the file at path is a copy of: the same file name (name)
// and the same bytes.  -1 if none.
static int local_copy(const FontList *l, const char *path, const char *name) {
    for (int i = 0; i < l->local_count; i++)
        if (strcmp(l->items[i].key, name) == 0 && same_content(l->items[i].path, path)) return i;
    return -1;
}

// Append an entry, copying path and key
static void add_entry(FontList *l, const char *path, const char *key, dev_t dev, ino_t ino) {
    FontEntry *items = NULL;
    if (l->count < FONT_LIST_MAX && !strpbrk(key, "\r\n"))
        items = grow(l->items, l->count, &l->capacity, sizeof(*l->items));
    if (!items) {
        l->dropped++;
        return;
    }
    l->items = items;
    FontEntry *e = &l->items[l->count];
    e->path = strdup(path);
    e->key = strdup(key);
    if (!e->path || !e->key) {
        free(e->path);
        free(e->key);
        l->dropped++;
        return;
    }
    e->dev = dev;
    e->ino = ino;
    l->count++;
}

static int entry_cmp(const void *a, const void *b) {
    const FontEntry *x = a, *y = b;
    const int c = strcmp(font_list_basename(x->key), font_list_basename(y->key));
    return c ? c : strcmp(x->key, y->key);
}

static void scan_local(FontList *l, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!has_font_ext(de->d_name)) continue;
        char path[FONT_PATH_MAX];
        if (!join(path, sizeof(path), dir, de->d_name)) { l->dropped++; continue; }
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        add_entry(l, path, de->d_name, st.st_dev, st.st_ino);
    }
    closedir(d);
}

static bool push_dir(Dir **array, int *count, int *capacity, const char *rel, int depth, bool linked) {
    Dir *dirs = grow(*array, *count, capacity, sizeof(**array));
    if (!dirs) return false;
    *array = dirs;
    char *copy = strdup(rel);
    if (!copy) return false;
    dirs[*count] = (Dir){ copy, depth, linked };
    (*count)++;
    return true;
}

// Append a candidate, copying rel.  False if it cannot be kept.
static bool push_file(Walk *w, const char *rel, const struct stat *st, bool linked) {
    if (w->nfiles >= FONT_LIST_MAX) return false;
    Candidate *files = grow(w->files, w->nfiles, &w->files_cap, sizeof(*w->files));
    if (!files) return false;
    w->files = files;
    char *copy = strdup(rel);
    if (!copy) return false;
    files[w->nfiles++] = (Candidate){ copy, st->st_dev, st->st_ino, linked };
    return true;
}

static void read_dir(Walk *w, FontList *l, const char *root, const Dir *dir) {
    char path[FONT_PATH_MAX];
    if (!join(path, sizeof(path), root, dir->rel)) { l->pruned++; return; }
    // (the root's join leaves "root/", which names the same directory)
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    for (int i = 0; i < w->nseen; i++)
        if (w->seen[i].dev == st.st_dev && w->seen[i].ino == st.st_ino) return;   // read already: a loop or a second route
    if (w->nseen >= FONT_SCAN_DIRS) { l->pruned++; return; }
    w->seen[w->nseen++] = (DirId){ st.st_dev, st.st_ino };

    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char rel[FONT_PATH_MAX], full[FONT_PATH_MAX];
        if (!join(rel, sizeof(rel), dir->rel, de->d_name) || !join(full, sizeof(full), root, rel)) {
            if (has_font_ext(de->d_name)) l->dropped++;
            else l->pruned++;
            continue;
        }
        if (lstat(full, &st) != 0) continue;
        const bool link = S_ISLNK(st.st_mode);
        if (link && stat(full, &st) != 0) continue;              // a broken or circular link
        if (S_ISDIR(st.st_mode)) {
            const bool pushed = dir->depth < FONT_SCAN_DEPTH &&
                (link ? push_dir(&w->links, &w->nlinks, &w->links_cap, rel, dir->depth + 1, true)
                      : push_dir(&w->dirs, &w->ndirs, &w->dirs_cap, rel, dir->depth + 1, dir->linked));
            if (!pushed) l->pruned++;
        } else if (S_ISREG(st.st_mode) && has_font_ext(de->d_name)) {
            // The value must fit config.ini with its prefix
            if (strlen(rel) + sizeof(FONT_SYSTEM_PREFIX) > FONT_PATH_MAX ||
                !push_file(w, rel, &st, link || dir->linked))
                l->dropped++;
        }
    }
    closedir(d);
}

// The same file together, the preferred route to it first
static int candidate_cmp(const void *a, const void *b) {
    const Candidate *x = a, *y = b;
    if (x->dev != y->dev) return x->dev < y->dev ? -1 : 1;
    if (x->ino != y->ino) return x->ino < y->ino ? -1 : 1;
    if (x->linked != y->linked) return x->linked ? 1 : -1;
    return strcmp(x->rel, y->rel);
}

static void scan_system(FontList *l, const char *root) {
    Walk *w = calloc(1, sizeof(*w));
    if (!w) { l->pruned++; return; }
    if (!push_dir(&w->dirs, &w->ndirs, &w->dirs_cap, "", 0, false)) l->pruned++;

    int next = 0;
    for (;;) {
        Dir dir;
        if (next < w->ndirs) {
            dir = w->dirs[next++];
        } else if (w->nlinks > 0) {
            // In byte order, so that the route chosen does not depend on readdir
            int first = 0;
            for (int i = 1; i < w->nlinks; i++)
                if (strcmp(w->links[i].rel, w->links[first].rel) < 0) first = i;
            dir = w->links[first];
            w->links[first] = w->links[--w->nlinks];
        } else {
            break;
        }
        read_dir(w, l, root, &dir);      // may move w->dirs: dir is a copy
        free(dir.rel);
    }

    if (w->nfiles > 1) qsort(w->files, (size_t)w->nfiles, sizeof(*w->files), candidate_cmp);
    for (int i = 0; i < w->nfiles; i++) {
        const Candidate *c = &w->files[i];
        if (i > 0 && c->dev == w->files[i - 1].dev && c->ino == w->files[i - 1].ino) continue;
        char path[FONT_PATH_MAX], key[FONT_PATH_MAX];
        if (!join(path, sizeof(path), root, c->rel)) { l->dropped++; continue; }
        if (local_copy(l, path, font_list_basename(c->rel)) >= 0) continue;   // listed as the local font
        snprintf(key, sizeof(key), "%s%s", FONT_SYSTEM_PREFIX, c->rel);   // fits: checked when found
        add_entry(l, path, key, c->dev, c->ino);
    }

    for (int i = 0; i < w->nfiles; i++) free(w->files[i].rel);
    free(w->files);
    free(w->dirs);
    free(w->links);
    free(w);
}

void font_list_free(FontList *list) {
    for (int i = 0; i < list->count; i++) {
        free(list->items[i].path);
        free(list->items[i].key);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

void font_list_scan(FontList *list, const char *local_dir, const char *system_dir) {
    font_list_free(list);
    scan_local(list, local_dir);
    list->local_count = list->count;
    if (list->count > 1) qsort(list->items, (size_t)list->count, sizeof(*list->items), entry_cmp);
    if (!system_dir) return;
    scan_system(list, system_dir);
    const int n = list->count - list->local_count;
    if (n > 1) qsort(list->items + list->local_count, (size_t)n, sizeof(*list->items), entry_cmp);
}

// A relative path with no ".." component
static bool relative_is_safe(const char *p) {
    if (!p[0] || p[0] == '/') return false;
    while (p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) return false;
        p = strchr(p, '/');
        if (p) p++;
    }
    return true;
}

// The local entry that the system font at path is a copy of, under the name it
// was asked for or, through a link, the name of the file itself.  -1 if none.
static int local_copy_of_system(const FontList *list, const char *path) {
    int i = local_copy(list, path, font_list_basename(path));
    if (i >= 0) return i;
    char *real = realpath(path, NULL);
    if (!real) return -1;
    i = local_copy(list, path, font_list_basename(real));
    free(real);
    return i;
}

int font_list_find(const FontList *list, const char *value, const char *system_dir) {
    if (!relative_is_safe(value)) return -1;
    const size_t plen = sizeof(FONT_SYSTEM_PREFIX) - 1;

    if (strncmp(value, FONT_SYSTEM_PREFIX, plen) != 0) {
        const char *name = font_list_basename(value);
        for (int i = 0; i < list->local_count; i++)
            if (strcmp(list->items[i].key, name) == 0) return i;
        return -1;
    }

    const char *rel = value + plen;
    if (!relative_is_safe(rel)) return -1;
    for (int i = list->local_count; i < list->count; i++)
        if (strcmp(list->items[i].key, value) == 0) return i;
    // Another route to a listed file (a link such as muterm.ttf)
    char path[FONT_PATH_MAX];
    struct stat st;
    if (!system_dir || !join(path, sizeof(path), system_dir, rel) || stat(path, &st) != 0) return -1;
    for (int i = list->local_count; i < list->count; i++)
        if (list->items[i].dev == st.st_dev && list->items[i].ino == st.st_ino) return i;
    // A copy of a local font, which is listed only as that
    return local_copy_of_system(list, path);
}

int font_list_find_path(const FontList *list, const char *path) {
    for (int i = 0; i < list->count; i++)
        if (strcmp(list->items[i].path, path) == 0) return i;
    return -1;
}

bool font_list_name_shared(const FontList *list, int i) {
    if (i < list->local_count || i >= list->count) return false;
    const char *name = font_list_basename(list->items[i].key);
    for (int j = 0; j < list->count; j++)
        if (j != i && strcmp(font_list_basename(list->items[j].key), name) == 0) return true;
    return false;
}
