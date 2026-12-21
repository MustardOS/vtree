#ifndef FILEACTIONS_H
#define FILEACTIONS_H

#include "appcontext.h"

/* The file changes chosen from the menus and the on-screen keyboard: filling
 * the clipboard, delete, symlink, rename, new file and new folder.  No UI and
 * no mode changes; those are the caller's.  Main thread only. */

/* What fileactions_clipboard_take() did. */
typedef enum {
    FILEACTIONS_CLIP_TAKEN,      /* the clipboard was filled */
    FILEACTIONS_CLIP_CLEARED,    /* it already held op, and is now empty */
    FILEACTIONS_CLIP_SWITCHED,   /* its entries are kept, its operation is now op */
    FILEACTIONS_CLIP_NO_MEMORY   /* left empty, the marks untouched */
} FileactionsClip;

/* Copy (op == OP_COPY) or Cut (op == OP_CUT).  With an empty clipboard, takes
 * the marked entries of the panes shown, unmarking them, or failing that the
 * active pane's selected entry (never ".."). */
FileactionsClip fileactions_clipboard_take(AppContext *ctx, FileOp op);

/* Append an entry.  Both strings are copied.  Returns false, leaving the
 * clipboard as it was, if out of memory. */
bool fileactions_clipboard_add(AppContext *ctx, const char *src_path, const char *name);

/* True if some entry's source path is exactly path. */
bool fileactions_clipboard_contains(const AppContext *ctx, const char *path);

/* Free every entry and leave the clipboard empty, with op OP_NONE.  Also the
 * release at shutdown.  Not while a paste thread is running. */
void fileactions_clipboard_clear(AppContext *ctx);

/* Delete the marked entries of the panes shown, or failing that the active
 * pane's selected entry (never ".."), and reload both panes.  The caller must
 * have had the delete confirmed. */
void fileactions_delete(AppContext *ctx);

/* Create a symlink in pane pane_idx for every clipboard entry, skipping names
 * that exist there, then empty the clipboard and reload both panes.  The caller
 * must know that the pane's filesystem supports symlinks. */
void fileactions_symlink(AppContext *ctx, int pane_idx);

/* What became of a name typed by the user. */
typedef enum {
    FILEACTIONS_NAME_OK,
    FILEACTIONS_NAME_INVALID,   /* empty, ".", ".." or containing '/'; nothing done */
    FILEACTIONS_NAME_EXISTS,    /* something else has that name; nothing done */
    FILEACTIONS_NAME_FAILED     /* any other failure; logged */
} FileactionsName;

/* The three below take a name typed by the user, relative to the folder dir.
 * None of them ever empties or replaces anything that exists, including an
 * entry the filesystem considers to have the same name (FAT and exFAT ignore
 * capitals).  The caller reports the result. */

/* Rename old_name to new_name and reload both panes.  Does nothing if the
 * names are the same.  Changing only the capitals of a name is allowed. */
FileactionsName fileactions_rename(AppContext *ctx, const char *dir, const char *old_name, const char *new_name);

/* Create an empty file and reload both panes. */
FileactionsName fileactions_new_file(AppContext *ctx, const char *dir, const char *name);

/* Create a folder and reload both panes. */
FileactionsName fileactions_new_dir(AppContext *ctx, const char *dir, const char *name);

#endif /* FILEACTIONS_H */
