#ifndef ICONS_H
#define ICONS_H

#include <SDL2/SDL.h>
#include "appcontext.h"

/* The UI icon textures, loaded from res/, and the file-type tests that choose
 * among them.  The textures are private to icons.c, which owns them.
 * IMG_Init() must have been called, and icons_destroy() must run before the
 * renderer passed to icons_load() is destroyed. */

/* In load order. */
typedef enum {
    ICON_FILE, ICON_FOLDER, ICON_IMG, ICON_TXT, ICON_DIRUP,
    ICON_COPY, ICON_CUT, ICON_PASTE, ICON_SYMLINK,
    ICON_RENAME, ICON_DELETE, ICON_SETTINGS, ICON_EXIT,
    ICON_NEWFILE, ICON_NEWFOLDER, ICON_ABOUT, ICON_DISKINFO,
    ICON_VIEWER, ICON_HEXVIEW, ICON_IMGVIEW, ICON_FILEINFO, ICON_EXEC,
    ICON_LOGO,
    ICON_COUNT
} IconId;

/* Load every icon, relative to the working directory.  A file that will not
 * load is logged and left NULL. */
void icons_load(SDL_Renderer *renderer);

/* Borrowed; NULL if the icon did not load.  Callers that change the colour or
 * alpha mod must restore it, as the texture is shared. */
SDL_Texture *icons_get(IconId id);

/* Judged by name alone: the built-in lists plus the extra extensions in the
 * configuration.  Case is ignored. */
bool is_text_file(AppContext *ctx, const char *name);
bool is_image_file(AppContext *ctx, const char *name);

/* The icon for a list entry, borrowed as from icons_get(); NULL if neither the
 * specific icon nor its fallback loaded. */
SDL_Texture *get_file_icon(AppContext *ctx, const FileEntry *fe);

/* Destroy all the icons. */
void icons_destroy(void);

#endif /* ICONS_H */
