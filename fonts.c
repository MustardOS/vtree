// fonts.c — font file list, selection, and the TTF handles in ctx->render
#include "fonts.h"
#include "fileop.h"
#include "render.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Font file list — populated by fonts_scan() at startup
// ---------------------------------------------------------------------------
#define MAX_FONT_FILES 64
static char font_files[MAX_FONT_FILES][MAX_PATH];
static int  font_file_count  = 0;
static int  current_font_idx = 0;
static int  loaded_font_idx  = -1;   // file the handles were opened from, -1 = none
static unsigned main_generation;     // changes whenever the five main handles are reopened

static bool has_font_ext(const char *name) {
    size_t nl = strlen(name);
    if (nl < 5) return false;
    const char *e = name + nl - 4;
    char lc[5];
    for (int i = 0; i < 4; i++) lc[i] = (char)tolower((unsigned char)e[i]);
    lc[4] = '\0';
    return strcmp(lc, ".ttf") == 0 || strcmp(lc, ".otf") == 0;
}

static const char *font_basename(const char *path) {
    const char *sl = strrchr(path, '/');
    return sl ? sl + 1 : path;
}

// Compare two font_files entries by basename for qsort
static int font_name_cmp(const void *a, const void *b) {
    return strcmp(font_basename(a), font_basename(b));
}

// ---------------------------------------------------------------------------
// Sized font sets: groups of handles whose pixel sizes the owner derives (the
// on-screen keyboard's four from its key size; the app-wide three small
// fonts from the Font: List, Header and Menu settings) rather than taking the five main
// handles' sizes.  They are opened on demand from the file the five
// main handles came from, by the owner's prepare function before anything is drawn
// in a frame.  One implementation serves all sets; a set may share one handle
// between slots of equal size.
// ---------------------------------------------------------------------------
#define SIZED_SET_MAX 4

typedef struct {
    const char *name;                 // for the log
    bool        share;                // handles of equal pixel size are one TTF_Font
    int         count;                // handles in the set, at most SIZED_SET_MAX
    int         open_px[SIZED_SET_MAX];   // sizes of the open handles
    int         open_file;            // font_files index they came from, -1 = none open
    int         fail_px[SIZED_SET_MAX];   // the request that failed last ...
    int         fail_file;            // ... and its file, -1 = no failure recorded
    unsigned    generation;           // changes whenever the handles do
} SizedFontSet;

// Compile-time checks (a negative array size is an error in C99): every set must
// fit the fixed arrays above
typedef char osk_set_fits[(OSK_FONT_COUNT <= SIZED_SET_MAX) ? 1 : -1];
typedef char small_set_fits[(FONT_SMALL_COUNT <= SIZED_SET_MAX) ? 1 : -1];

// The OSK's handles are all different sizes' worth and stay separate; the settings
// page's three small roles (keybind badges, group headings, L1/R1 badges) share a
// handle where their sizes are equal.
static SizedFontSet osk_set      = { "OSK",      false, OSK_FONT_COUNT,      { 0 }, -1, { 0 }, -1, 0 };
static SizedFontSet small_set    = { "Small",    true,  FONT_SMALL_COUNT,    { 0 }, -1, { 0 }, -1, 0 };

// Close a set's handles, each distinct TTF_Font once (shared handles appear in
// several slots).  The caller drops the glyph cache.
static void set_close(SizedFontSet *s, TTF_Font **handles) {
    for (int i = 0; i < s->count; i++) {
        bool dup = false;
        for (int j = 0; j < i; j++) if (handles[j] == handles[i]) dup = true;
        if (handles[i] && !dup) TTF_CloseFont(handles[i]);
    }
    for (int i = 0; i < s->count; i++) handles[i] = NULL;
    s->open_file = -1;
    s->generation++;
}

// Open every handle of the set at px[], or none.  Returns true if all are open
// at those sizes.  Cheap when nothing changed.  A failed request is logged once
// and not retried until the request or the main fonts change.
static bool set_ensure(SizedFontSet *s, TTF_Font **handles, const int *px) {
    if (loaded_font_idx < 0) return false;       // no font file to open from

    bool same = s->open_file == loaded_font_idx;
    for (int i = 0; same && i < s->count; i++)
        same = handles[i] && s->open_px[i] == px[i];
    if (same) return true;

    if (s->fail_file == loaded_font_idx && memcmp(s->fail_px, px, sizeof(int) * (size_t)s->count) == 0)
        return false;                            // already failed for exactly this

    const char *fp = font_files[loaded_font_idx];
    TTF_Font *fresh[SIZED_SET_MAX];
    bool owns[SIZED_SET_MAX];                    // false: this slot shares an earlier slot's handle
    for (int i = 0; i < s->count; i++) {
        fresh[i] = NULL;
        owns[i] = true;
        if (s->share)
            for (int j = 0; j < i && owns[i]; j++)
                if (px[j] == px[i]) { fresh[i] = fresh[j]; owns[i] = false; }
        if (owns[i]) fresh[i] = px[i] >= 1 ? TTF_OpenFont(fp, px[i]) : NULL;   // a size below 1 is a failure
        if (!fresh[i]) {
            vtree_log("%s font load FAILED: %s at %dpt: %s\n", s->name, fp, px[i],
                      px[i] >= 1 ? TTF_GetError() : "invalid size");
            while (i > 0) { --i; if (owns[i]) TTF_CloseFont(fresh[i]); }   // only what this call opened, once each
            set_close(s, handles);
            destroy_glyph_cache();               // entries for the closed handles
            s->fail_file = loaded_font_idx;
            memcpy(s->fail_px, px, sizeof(int) * (size_t)s->count);
            return false;
        }
    }

    set_close(s, handles);
    for (int i = 0; i < s->count; i++) {
        handles[i] = fresh[i];
        s->open_px[i] = px[i];
    }
    s->open_file = loaded_font_idx;
    s->fail_file = -1;
    destroy_glyph_cache();
    return true;
}

// Close every set and forget failures (the main fonts or the file list changed)
static void sets_close(AppRender *r) {
    set_close(&osk_set, r->font_osk);
    set_close(&small_set, r->font_small);
    osk_set.fail_file = small_set.fail_file = -1;
}

bool fonts_osk_ensure(AppContext *ctx, const int px[OSK_FONT_COUNT]) {
    return set_ensure(&osk_set, ctx->render.font_osk, px);
}

unsigned fonts_osk_generation(void) {
    return osk_set.generation;
}

bool fonts_small_ensure(AppContext *ctx, const int px[FONT_SMALL_COUNT]) {
    return set_ensure(&small_set, ctx->render.font_small, px);
}

unsigned fonts_small_generation(void) {
    return small_set.generation;
}

void fonts_scan(AppContext *ctx) {
    font_file_count = 0;
    loaded_font_idx = -1;
    // The list changes, so file indices mean something else: drop the sized
    // sets (and the cache that may hold them) and the failure records
    sets_close(&ctx->render);
    destroy_glyph_cache();

    // Scan fonts/ subdirectory next to the executable — the only font source
    char fonts_dir[MAX_PATH];
    snprintf(fonts_dir, MAX_PATH, "%s/fonts", ctx->render.exe_dir);
    DIR *d = opendir(fonts_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && font_file_count < MAX_FONT_FILES) {
            if (!has_font_ext(de->d_name)) continue;
            snprintf(font_files[font_file_count++], MAX_PATH, "%s/%s", fonts_dir, de->d_name);
        }
        closedir(d);
    }

    // Sort all entries by basename
    if (font_file_count > 1)
        qsort(font_files, font_file_count, MAX_PATH, font_name_cmp);

    // Match current_font_idx to cfg.font_path; if blank, use first available font
    current_font_idx = 0;
    if (ctx->config.cfg.font_path[0]) {
        const char *want = font_basename(ctx->config.cfg.font_path);
        for (int i = 0; i < font_file_count; i++) {
            if (strcmp(font_basename(font_files[i]), want) == 0) { current_font_idx = i; break; }
        }
    }

    // Keep the resolved full path in sync for hexview auto-sizer
    if (font_file_count > 0)
        copy_str(ctx->render.font_path, font_files[current_font_idx], sizeof(ctx->render.font_path));
}

void fonts_log_list(void) {
    vtree_log("Fonts found: %d\n", font_file_count);
    for (int i = 0; i < font_file_count; i++)
        vtree_log("  [%d] %s%s\n", i, font_files[i], i == current_font_idx ? "  <active>" : "");
}

#define FONT_HANDLES 5

// Open all five handles from font_files[idx], or none of them.  On success the
// old handles are closed, the glyph cache is dropped, and the selection and
// render.font_path move to idx.  On failure nothing changes.  The sized sets
// are closed too; their owners' prepare functions reopen them next frame.
static bool load_font(AppContext *ctx, int idx) {
    AppRender *r = &ctx->render;
    const char *fp = font_files[idx];
    TTF_Font **slot[FONT_HANDLES] = {
        &r->font_list, &r->font_header, &r->font_footer, &r->font_menu, &r->font_hex
    };
    // The effective sizes (render.ui, from fonts_open/fonts_reload), not the stored overrides
    const int size[FONT_HANDLES] = {
        r->ui.font_px[UI_FONT_LIST], r->ui.font_px[UI_FONT_HEADER], r->ui.font_px[UI_FONT_FOOTER],
        r->ui.font_px[UI_FONT_MENU], r->ui.font_px[UI_FONT_HEX]
    };
    TTF_Font *fresh[FONT_HANDLES];

    for (int i = 0; i < FONT_HANDLES; i++) {
        fresh[i] = TTF_OpenFont(fp, size[i]);
        if (!fresh[i]) {
            vtree_log("Font load FAILED: %s at %dpt: %s\n", fp, size[i], TTF_GetError());
            while (i > 0) TTF_CloseFont(fresh[--i]);
            return false;
        }
    }

    for (int i = 0; i < FONT_HANDLES; i++) {
        if (*slot[i]) TTF_CloseFont(*slot[i]);
        *slot[i] = fresh[i];
    }
    sets_close(r);
    destroy_glyph_cache();
    main_generation++;
    current_font_idx = loaded_font_idx = idx;
    copy_str(r->font_path, fp, sizeof(r->font_path));
    return true;
}

unsigned fonts_main_generation(void) {
    return main_generation;
}

// The effective sizes for the logical screen size and the stored overrides
static void compute_ui(AppContext *ctx) {
    ui_scale_compute(ctx->render.view_w, ctx->render.view_h, ctx->config.cfg.font_override, &ctx->render.ui);
}

static void log_reloaded(const AppContext *ctx) {
    const UiScale *u = &ctx->render.ui;
    vtree_log("Fonts reloaded: %s  list=%d header=%d footer=%d menu=%d hex=%d\n",
              font_files[current_font_idx], u->font_px[UI_FONT_LIST], u->font_px[UI_FONT_HEADER],
              u->font_px[UI_FONT_FOOTER], u->font_px[UI_FONT_MENU], u->font_px[UI_FONT_HEX]);
}

// Open the five handles from the selected font file at render.ui, or else from the
// first of the following files that loads.  False if none loads.
static bool open_first_loadable(AppContext *ctx) {
    const UiScale *u = &ctx->render.ui;
    int selected = current_font_idx;
    for (int n = 0; n < font_file_count; n++) {
        int idx = (selected + n) % font_file_count;
        if (!load_font(ctx, idx)) continue;
        vtree_log("Font: %s\n", font_files[idx]);
        vtree_log("  list=%dpx OK  header=%dpx OK  footer=%dpx OK  menu=%dpx OK  hex=%dpx OK  (scale %d/%d, max %dpx)\n",
                  u->font_px[UI_FONT_LIST], u->font_px[UI_FONT_HEADER], u->font_px[UI_FONT_FOOTER],
                  u->font_px[UI_FONT_MENU], u->font_px[UI_FONT_HEX], u->num, u->den, u->font_max);
        return true;
    }
    return false;
}

void fonts_open(AppContext *ctx) {
    compute_ui(ctx);                             // even with no font to open: the sizes are still defined
    if (font_file_count == 0) {
        vtree_log("WARNING: no fonts found in ./fonts/ — text will not render\n");
        return;
    }
    // The selected font first, then the others in list order after it
    if (open_first_loadable(ctx)) return;

    // Nothing opened at the configured sizes: if some were overrides, they may be what
    // no font file will do (a size too large to rasterise); try once with every role
    // auto.  The overrides stay in the config; render.ui shows the sizes really in use.
    bool any_override = false;
    for (int r = 0; r < UI_FONT_ROLES; r++) if (ctx->config.cfg.font_override[r] > 0) any_override = true;
    if (any_override) {
        vtree_log("No font opened at the configured sizes; trying the automatic sizes\n");
        ui_scale_compute(ctx->render.view_w, ctx->render.view_h, NULL, &ctx->render.ui);
        if (open_first_loadable(ctx)) return;
    }
    vtree_log("WARNING: no font could be loaded — text will not render\n");
}

bool fonts_reload(AppContext *ctx) {
    if (font_file_count == 0) {                  // nothing to open: the sizes are still defined
        compute_ui(ctx);
        return true;
    }
    // Recompute the sizes first; if the new ones cannot be opened the old handles stay,
    // so the old sizes must stay with them
    const UiScale previous = ctx->render.ui;
    compute_ui(ctx);
    if (load_font(ctx, current_font_idx)) {
        log_reloaded(ctx);
        return true;
    }
    ctx->render.ui = previous;
    // The old handles stay: move the selection back to the file they came from
    if (loaded_font_idx >= 0) {
        current_font_idx = loaded_font_idx;
        copy_str(ctx->render.font_path, font_files[current_font_idx], sizeof(ctx->render.font_path));
    }
    return false;
}

bool fonts_refresh(AppContext *ctx) {
    if (font_file_count > 0 && loaded_font_idx == current_font_idx && ctx->render.font_list) {
        UiScale want;
        ui_scale_compute(ctx->render.view_w, ctx->render.view_h, ctx->config.cfg.font_override, &want);
        if (ui_scale_equal(&want, &ctx->render.ui)) return true;      // nothing differs
    }
    return fonts_reload(ctx);
}

void fonts_close(AppContext *ctx) {
    AppRender *r = &ctx->render;
    if (r->font_list)   TTF_CloseFont(r->font_list);
    if (r->font_header) TTF_CloseFont(r->font_header);
    if (r->font_footer) TTF_CloseFont(r->font_footer);
    if (r->font_menu)   TTF_CloseFont(r->font_menu);
    if (r->font_hex)    TTF_CloseFont(r->font_hex);
    r->font_list = r->font_header = r->font_footer = r->font_menu = r->font_hex = NULL;
    sets_close(r);
}

bool fonts_cycle(AppContext *ctx, int dir) {
    if (font_file_count < 1) return false;
    // Skip fonts that will not load, at most once round the list
    int idx = current_font_idx;
    for (int n = 0; n < font_file_count; n++) {
        idx = (idx + dir + font_file_count) % font_file_count;
        if (!load_font(ctx, idx)) continue;
        const char *bn = font_basename(font_files[idx]);
        vtree_log("Font file: %s -> %s\n", ctx->config.cfg.font_path, bn);
        copy_str(ctx->config.cfg.font_path, bn, sizeof(ctx->config.cfg.font_path));
        log_reloaded(ctx);
        return true;
    }
    return false;
}

int fonts_current_index(void) {
    return current_font_idx;
}

void fonts_restore_index(AppContext *ctx, int idx) {
    if (idx < 0 || idx >= font_file_count) return;       // not a selection this list can hold
    current_font_idx = idx;
    if (font_file_count > 0 && current_font_idx < font_file_count)
        copy_str(ctx->render.font_path, font_files[current_font_idx], sizeof(ctx->render.font_path));
}

const char *fonts_current_name(void) {
    if (font_file_count > 0 && current_font_idx < font_file_count)
        return font_basename(font_files[current_font_idx]);
    return NULL;
}
