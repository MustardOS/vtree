// icons.c — UI icon textures and file-type detection
#include "icons.h"
#include <SDL2/SDL_image.h>
#include <string.h>
#include <ctype.h>

static const char *const icon_paths[ICON_COUNT] = {
    [ICON_FILE]     = "res/file.png",     [ICON_FOLDER]    = "res/folder.png",
    [ICON_IMG]      = "res/img.png",      [ICON_TXT]       = "res/txt.png",
    [ICON_DIRUP]    = "res/dirup.png",    [ICON_COPY]      = "res/copy.png",
    [ICON_CUT]      = "res/cut.png",      [ICON_PASTE]     = "res/paste.png",
    [ICON_SYMLINK]  = "res/symlink.png",
    [ICON_RENAME]   = "res/rename.png",   [ICON_DELETE]    = "res/delete.png",
    [ICON_SETTINGS] = "res/settings.png", [ICON_EXIT]      = "res/exit.png",
    [ICON_NEWFILE]  = "res/newfile.png",  [ICON_NEWFOLDER] = "res/newfolder.png",
    [ICON_ABOUT]    = "res/about.png",
    [ICON_DISKINFO] = "res/disk.png",
    [ICON_VIEWER]   = "res/viewer.png",   [ICON_HEXVIEW]   = "res/hexview.png",
    [ICON_IMGVIEW]  = "res/imgview.png",  [ICON_FILEINFO]  = "res/fileinfo.png",
    [ICON_EXEC]     = "res/exec.png",
    [ICON_LOGO]     = "res/logo.png",
};

static SDL_Texture *icons[ICON_COUNT];   /* owned; freed by icons_destroy() */

void icons_load(SDL_Renderer *renderer) {
    int ok = 0, missing = 0;
    for (int i = 0; i < ICON_COUNT; i++) {
        icons[i] = IMG_LoadTexture(renderer, icon_paths[i]);
        if (icons[i]) ok++;
        else { missing++; vtree_log("  MISSING texture: %s\n", icon_paths[i]); }
    }
    vtree_log("Textures: %d/%d loaded%s\n", ok, (int)ICON_COUNT,
              missing ? " (see MISSING lines above)" : "");
}

SDL_Texture *icons_get(IconId id) {
    return icons[id];
}

// ---------------------------------------------------------------------------
// File-type detection
// ---------------------------------------------------------------------------
bool is_text_file(AppContext *ctx, const char *name) {
    static const char *text_exts[] = {
        ".txt", ".md", ".cfg", ".ini", ".conf", ".log", ".lua", ".c", ".h",
        ".cpp", ".cc", ".py", ".sh", ".bash", ".json", ".xml", ".yaml", ".yml",
        ".csv", ".html", ".htm", ".css", ".js", ".ts", ".toml", ".rs", ".go",
        ".java", ".kt", ".swift", ".rb", ".pl", ".asm", ".s", ".nfo", ".me",
        ".readme", ".license", ".makefile", ".cmake", ".diff", ".patch",
        NULL
    };
    const char *dot = strrchr(name, '.');
    if (!dot) {
        const char *textnames[] = { "makefile", "readme", "license", "authors",
                                    "changelog", "copying", "install", NULL };
        char lower[256]; int i = 0;
        while (name[i] && i < 255) { lower[i] = (char)tolower((unsigned char)name[i]); i++; }
        lower[i] = '\0';
        for (int j = 0; textnames[j]; j++)
            if (strcmp(lower, textnames[j]) == 0) return true;
        return false;
    }
    char lower[32]; int i = 0;
    while (dot[i] && i < 31) { lower[i] = (char)tolower((unsigned char)dot[i]); i++; }
    lower[i] = '\0';
    for (int j = 0; text_exts[j]; j++)
        if (strcmp(lower, text_exts[j]) == 0) return true;
    // Check extra extensions from config
    for (int j = 0; j < ctx->config.cfg.extra_text_ext_count; j++)
        if (strcmp(lower, ctx->config.cfg.extra_text_exts[j]) == 0) return true;
    return false;
}

bool is_image_file(AppContext *ctx, const char *name) {
    static const char *img_exts[] = {
        ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga", ".tiff", ".tif", ".webp", ".lbm",
        ".pnm", ".pbm", ".pgm", ".ppm", ".xcf", ".xpm", ".svg",
        NULL
    };
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char lower[32]; int i = 0;
    while (dot[i] && i < 31) { lower[i] = (char)tolower((unsigned char)dot[i]); i++; }
    lower[i] = '\0';
    for (int j = 0; img_exts[j]; j++)
        if (strcmp(lower, img_exts[j]) == 0) return true;
    // Check extra extensions from config
    for (int j = 0; j < ctx->config.cfg.extra_image_ext_count; j++)
        if (strcmp(lower, ctx->config.cfg.extra_image_exts[j]) == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Icon selection — returns the best matching texture for a file entry.
// Falls back gracefully: specific → ICON_FILE → NULL.
// ---------------------------------------------------------------------------
SDL_Texture *get_file_icon(AppContext *ctx, const FileEntry *fe) {
    IconId id = ICON_FILE;
    if (fe->is_dir) {
        if (strcmp(fe->name, "..") != 0)
            return icons_get(ICON_FOLDER);
        SDL_Texture *up = icons_get(ICON_DIRUP);
        return up ? up : icons_get(ICON_FOLDER);
    }
    if (is_image_file(ctx, fe->name))     id = ICON_IMG;
    else if (is_text_file(ctx, fe->name)) id = ICON_TXT;
    SDL_Texture *icn = icons_get(id);
    return icn ? icn : icons_get(ICON_FILE);
}

void icons_destroy(void) {
    for (int i = 0; i < ICON_COUNT; i++) {
        SDL_DestroyTexture(icons[i]);
        icons[i] = NULL;
    }
}
