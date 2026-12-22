// fonts.c — font file list, selection, and the TTF handles in ctx->render
#include "fonts.h"
#include "fileop.h"
#include "font_list.h"
#include "font_name.h"
#include "render.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// The bundled fixed-width font, for views that need one whatever is selected
#define FIXED_FONT_FILE "JetBrainsMono-Medium.ttf"

// A selection and the handles outlive a rescan, so the list's indices are never
// used to remember them across one: the loaded file is remembered by its path
static FontList list;                      // owned; released by fonts_close()
static bool     list_has_system;           // whether the list was made with the system fonts
static int      current_font_idx = 0;
static char     loaded_path[MAX_PATH];     // file the handles were opened from, "" = none
static unsigned main_generation;           // changes whenever the five main handles are reopened

// The shown name of one file, read when first asked for
static char display_name[FONT_NAME_LEN];
static int  display_idx = -1;              // entry it belongs to, -1 = none

typedef char paths_fit[(MAX_PATH >= FONT_PATH_MAX) ? 1 : -1];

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
    bool        open;                 // opened from the main handles' file
    int         fail_px[SIZED_SET_MAX];   // the request that failed last ...
    bool        failed;               // ... if one is recorded
    unsigned    generation;           // changes whenever the handles do
} SizedFontSet;

// Compile-time checks (a negative array size is an error in C99): every set must
// fit the fixed arrays above
typedef char osk_set_fits[(OSK_FONT_COUNT <= SIZED_SET_MAX) ? 1 : -1];
typedef char small_set_fits[(FONT_SMALL_COUNT <= SIZED_SET_MAX) ? 1 : -1];

// The OSK's handles are all different sizes' worth and stay separate; the settings
// page's three small roles (keybind badges, group headings, L1/R1 badges) share a
// handle where their sizes are equal.
static SizedFontSet osk_set      = { "OSK",      false, OSK_FONT_COUNT,      { 0 }, false, { 0 }, false, 0 };
static SizedFontSet small_set    = { "Small",    true,  FONT_SMALL_COUNT,    { 0 }, false, { 0 }, false, 0 };

// Close a set's handles, each distinct TTF_Font once (shared handles appear in
// several slots).  The caller drops the glyph cache.
static void set_close(SizedFontSet *s, TTF_Font **handles) {
    for (int i = 0; i < s->count; i++) {
        bool dup = false;
        for (int j = 0; j < i; j++) if (handles[j] == handles[i]) dup = true;
        if (handles[i] && !dup) TTF_CloseFont(handles[i]);
    }
    for (int i = 0; i < s->count; i++) handles[i] = NULL;
    s->open = false;
    s->generation++;
}

// Open every handle of the set at px[], or none.  Returns true if all are open
// at those sizes.  Cheap when nothing changed.  A failed request is logged once
// and not retried until the request or the main fonts change.
static bool set_ensure(SizedFontSet *s, TTF_Font **handles, const int *px) {
    if (!loaded_path[0]) return false;           // no font file to open from

    bool same = s->open;
    for (int i = 0; same && i < s->count; i++)
        same = handles[i] && s->open_px[i] == px[i];
    if (same) return true;

    if (s->failed && memcmp(s->fail_px, px, sizeof(int) * (size_t)s->count) == 0)
        return false;                            // already failed for exactly this

    const char *fp = loaded_path;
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
            s->failed = true;
            memcpy(s->fail_px, px, sizeof(int) * (size_t)s->count);
            return false;
        }
    }

    set_close(s, handles);
    for (int i = 0; i < s->count; i++) {
        handles[i] = fresh[i];
        s->open_px[i] = px[i];
    }
    s->open = true;
    s->failed = false;
    destroy_glyph_cache();
    return true;
}

// Close every set and forget failures (the main fonts changed)
static void sets_close(AppRender *r) {
    set_close(&osk_set, r->font_osk);
    set_close(&small_set, r->font_small);
    osk_set.failed = small_set.failed = false;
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

// ---------------------------------------------------------------------------
// The list and the selection
// ---------------------------------------------------------------------------
static void sync_font_path(AppContext *ctx) {
    if (current_font_idx < list.count)
        copy_str(ctx->render.font_path, list.items[current_font_idx].path, sizeof(ctx->render.font_path));
}

// The entry cfg.font_path names, or else the default: the first of the list
static int configured_index(const AppContext *ctx) {
    const char *want = ctx->config.cfg.font_path;
    const int i = font_list_find(&list, want, FONT_SYSTEM_DIR);
    if (i >= 0) return i;
    if (want[0]) vtree_log("Font not available: %s; using the default\n", want);
    return 0;
}

// (Re)build the list as cfg.show_system_fonts says.  The selection is left to the caller.
static void build_list(AppContext *ctx) {
    char fonts_dir[MAX_PATH];
    snprintf(fonts_dir, MAX_PATH, "%s/fonts", ctx->render.exe_dir);
    list_has_system = ctx->config.cfg.show_system_fonts;
    font_list_scan(&list, fonts_dir, list_has_system ? FONT_SYSTEM_DIR : NULL);
    display_idx = -1;
    current_font_idx = 0;
    if (list.dropped || list.pruned)
        vtree_log("WARNING: font scan left out %d font file(s) and %d folder(s)\n", list.dropped, list.pruned);
}

void fonts_scan(AppContext *ctx) {
    build_list(ctx);
    current_font_idx = configured_index(ctx);
    sync_font_path(ctx);
}

bool fonts_system_available(void) {
    return font_list_dir_exists(FONT_SYSTEM_DIR);
}

void fonts_log_list(void) {
    vtree_log("Fonts found: %d\n", list.count);
    for (int i = 0; i < list.count; i++)
        vtree_log("  [%d] %s%s\n", i, list.items[i].path, i == current_font_idx ? "  <active>" : "");
}

#define FONT_HANDLES 5

// Open all five handles from entry idx, or none of them.  On success the
// old handles are closed, the glyph cache is dropped, and the selection and
// render.font_path move to idx.  On failure nothing changes.  The sized sets
// are closed too; their owners' prepare functions reopen them next frame.
static bool load_font(AppContext *ctx, int idx) {
    AppRender *r = &ctx->render;
    const char *fp = list.items[idx].path;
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
    current_font_idx = idx;
    copy_str(loaded_path, fp, sizeof(loaded_path));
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
              loaded_path, u->font_px[UI_FONT_LIST], u->font_px[UI_FONT_HEADER],
              u->font_px[UI_FONT_FOOTER], u->font_px[UI_FONT_MENU], u->font_px[UI_FONT_HEX]);
}

// Open the five handles from the selected font file at render.ui, or else from the
// first of the following files that loads.  False if none loads.
static bool open_first_loadable(AppContext *ctx) {
    const UiScale *u = &ctx->render.ui;
    int selected = current_font_idx;
    for (int n = 0; n < list.count; n++) {
        int idx = (selected + n) % list.count;
        if (!load_font(ctx, idx)) continue;
        vtree_log("Font: %s\n", loaded_path);
        vtree_log("  list=%dpx OK  header=%dpx OK  footer=%dpx OK  menu=%dpx OK  hex=%dpx OK  (scale %d/%d, max %dpx)\n",
                  u->font_px[UI_FONT_LIST], u->font_px[UI_FONT_HEADER], u->font_px[UI_FONT_FOOTER],
                  u->font_px[UI_FONT_MENU], u->font_px[UI_FONT_HEX], u->num, u->den, u->font_max);
        return true;
    }
    return false;
}

void fonts_open(AppContext *ctx) {
    compute_ui(ctx);                             // even with no font to open: the sizes are still defined
    if (list.count == 0) {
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
    if (list.count == 0) {                       // nothing to open: the sizes are still defined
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
    const int idx = font_list_find_path(&list, loaded_path);
    if (idx >= 0) {
        current_font_idx = idx;
        sync_font_path(ctx);
    }
    return false;
}

bool fonts_refresh(AppContext *ctx) {
    if (current_font_idx < list.count && ctx->render.font_list &&
        strcmp(list.items[current_font_idx].path, loaded_path) == 0) {
        UiScale want;
        ui_scale_compute(ctx->render.view_w, ctx->render.view_h, ctx->config.cfg.font_override, &want);
        if (ui_scale_equal(&want, &ctx->render.ui)) return true;      // nothing differs
    }
    return fonts_reload(ctx);
}

void fonts_set_system(AppContext *ctx) {
    const int loaded = font_list_find_path(&list, loaded_path);
    const bool system_in_use = loaded >= list.local_count;
    build_list(ctx);
    const bool fall_back = system_in_use && !list_has_system;
    current_font_idx = fall_back ? 0 : configured_index(ctx);
    sync_font_path(ctx);
    if (list.count == 0) return;                 // the handles in use stay
    if (fall_back)
        copy_str(ctx->config.cfg.font_path, list.items[0].key, sizeof(ctx->config.cfg.font_path));
    if (strcmp(list.items[current_font_idx].path, loaded_path) != 0 && !open_first_loadable(ctx)) {
        const int idx = font_list_find_path(&list, loaded_path);
        if (idx >= 0) { current_font_idx = idx; sync_font_path(ctx); }
    }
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
    font_list_free(&list);
    loaded_path[0] = '\0';
    current_font_idx = 0;
    display_idx = -1;
}

bool fonts_cycle(AppContext *ctx, int dir) {
    if (list.count < 1) return false;
    // Skip fonts that will not load, at most once round the list
    int idx = current_font_idx;
    for (int n = 0; n < list.count; n++) {
        idx = (idx + dir + list.count) % list.count;
        if (!load_font(ctx, idx)) continue;
        const char *key = list.items[idx].key;
        vtree_log("Font file: %s -> %s\n", ctx->config.cfg.font_path, key);
        copy_str(ctx->config.cfg.font_path, key, sizeof(ctx->config.cfg.font_path));
        log_reloaded(ctx);
        return true;
    }
    return false;
}

const char *fonts_selected_path(void) {
    return current_font_idx < list.count ? list.items[current_font_idx].path : "";
}

void fonts_restore(AppContext *ctx, const char *path) {
    if (list_has_system != ctx->config.cfg.show_system_fonts) build_list(ctx);
    const int idx = font_list_find_path(&list, path);
    current_font_idx = idx >= 0 ? idx : configured_index(ctx);
    sync_font_path(ctx);
}

const char *fonts_current_display_name(void) {
    if (current_font_idx >= list.count) return NULL;
    if (display_idx != current_font_idx) {
        // Only this file is opened; one that will not open shows as its file name
        const FontEntry *e = &list.items[current_font_idx];
        display_name[0] = '\0';
        TTF_Font *f = TTF_OpenFont(e->path, 12);   // any size: only the names are read
        if (f) {
            // The strings belong to the handle: copied before it is closed
            font_name_compose(TTF_FontFaceFamilyName(f), TTF_FontFaceStyleName(f),
                              display_name, FONT_NAME_LEN);
            TTF_CloseFont(f);
        } else {
            vtree_log("Font name not read: %s: %s\n", e->path, TTF_GetError());
        }
        font_name_finish(display_name, font_list_basename(e->key),
                         font_list_name_shared(&list, current_font_idx) ? e->key : NULL);
        display_idx = current_font_idx;
    }
    return display_name;
}

const char *fonts_current_name(void) {
    return current_font_idx < list.count ? list.items[current_font_idx].key : NULL;
}

bool fonts_fixed_path(const AppContext *ctx, char *out, size_t cap) {
    if (cap == 0) return false;
    const int n = snprintf(out, cap, "%s/fonts/%s", ctx->render.exe_dir, FIXED_FONT_FILE);
    struct stat st;
    if (n >= 0 && (size_t)n < cap && stat(out, &st) == 0 && S_ISREG(st.st_mode)) return true;
    // Without the bundled file, the selected font
    copy_str(out, ctx->render.font_path, cap);
    return out[0] != '\0';
}
