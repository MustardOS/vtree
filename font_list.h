#ifndef FONT_LIST_H
#define FONT_LIST_H

#include <stdbool.h>
#include <sys/types.h>

/* The list of font files: those in the application's fonts/ directory and,
 * optionally, those found under the system font directory.  No SDL and no
 * global state; the host tests drive it with temporary directories. */

#ifndef FONT_SYSTEM_DIR              /* (a host build can point it elsewhere) */
#define FONT_SYSTEM_DIR    "/opt/muos/share/font"
#endif
#define FONT_SYSTEM_PREFIX "system/"   /* config.ini values naming a system font */
#define FONT_SCAN_DEPTH    8           /* directory levels below the system font directory */
#define FONT_SCAN_DIRS     2048        /* directories read in one scan */
#define FONT_LIST_MAX      4096        /* files; a guard against a runaway tree */
#define FONT_PATH_MAX      1024        /* paths and config values, NUL included */

typedef struct {
    char *path;          /* what to open */
    char *key;           /* config.ini value: the file name, or "system/<relative path>" */
    dev_t dev;
    ino_t ino;
} FontEntry;

typedef struct {
    FontEntry *items;    /* local fonts first, then system fonts; each part by file name */
    int        count;
    int        capacity;
    int        local_count;
    int        dropped;  /* font files left out: list full, path too long, line break in the name, no memory */
    int        pruned;   /* directories left unread: too deep, too many, path too long, no memory */
} FontList;

/* Replace *list (zeroed, or from an earlier scan) with the fonts in local_dir and,
 * unless system_dir is NULL, those under system_dir.  A font file is a regular
 * file (or a link to one) named *.ttf or *.otf.  Under system_dir, links are
 * followed and each real file is listed once: under its own path if it has one
 * inside the tree, else under the first link to it in byte order.  A system file
 * with the file name, size and bytes of a local one is not listed.  A missing
 * directory contributes nothing. */
void font_list_scan(FontList *list, const char *local_dir, const char *system_dir);

/* Release the list and zero it. */
void font_list_free(FontList *list);

/* The entry a config.ini value names, or -1.  "system/<rel>" names a system font
 * (also through a link to a listed file under system_dir); one that is a copy of
 * a local font names the local entry, whether or not the list has system fonts.
 * Anything else names a local font by its file name.  Absolute paths and ".."
 * components name nothing. */
int font_list_find(const FontList *list, const char *value, const char *system_dir);

/* The entry with this path to open, or -1. */
int font_list_find_path(const FontList *list, const char *path);

/* Whether entry i is a system font with the file name of another entry.  Always
 * false for a local font: those are never told apart by their path. */
bool font_list_name_shared(const FontList *list, int i);

/* The part after the last '/'. */
const char *font_list_basename(const char *path);

/* Whether dir is a directory (or a link to one). */
bool font_list_dir_exists(const char *dir);

#endif /* FONT_LIST_H */
