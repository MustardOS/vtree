// imgview.c — image viewer for vTree
// -----------------------------------------------------------------------------
// Layout:
//   header bar  — filename  |  WxH px  |  zoom %
//   image area  — centred, fit-to-screen by default, pannable when zoomed
//   footer bar  — key hints
//
// Controls (actual buttons depend on key bindings in config.ini):
//   D-pad          pan image (when zoomed beyond fit)
//   L1 / R1        previous / next image in directory
//   Y              zoom in  (+25% per press, max 800%)
//   X              zoom out (−25% per press, min 25%)
//   k_confirm      toggle 1:1 (actual pixels) vs fit-to-screen
//   k_mark         reset to fit-to-screen
//   k_back         close, return to explorer
// -----------------------------------------------------------------------------
#include "imgview.h"
#include "fileop.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_draw.h"
#include <SDL2/SDL_image.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef struct {
    char        path[MAX_PATH];
    char        dir[MAX_PATH];      // directory containing the file
    SDL_Texture *tex;
    int         img_w, img_h;       // original image dimensions in pixels
    bool        load_failed;

    // Zoom — stored as a rational: zoom_num/zoom_den.
    // At fit-to-screen both values are set to match the fit factor.
    // We track a float for simplicity and snap to nice percentages.
    float       zoom;               // current zoom factor (1.0 = 100%)
    float       fit_zoom;           // zoom that makes image fill the view

    // Pan offsets (pixels in image space, positive = panned right/down)
    int         pan_x, pan_y;

    bool        at_fit;             // true when zoom == fit_zoom (reset state)

    // Sibling image navigation
    char        siblings[MAX_FILES][256];  // basenames of image files in dir
    int         sibling_count;
    int         sibling_idx;        // index of current file in siblings[]
} ImgViewState;

static ImgViewState iv;

// ---------------------------------------------------------------------------
// Known image extensions — must match is_image_file() in icons.c
// ---------------------------------------------------------------------------
static bool iv_is_image(const char *name) {
    static const char *exts[] = {
        ".png",".jpg",".jpeg",".bmp",".gif",".tga",
        ".tiff",".tif",".webp",".lbm",".pnm",".pbm",".pgm",".ppm",".xcf",".xpm",
        NULL
    };
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char lo[16]; int i = 0;
    while (dot[i] && i < 15) { lo[i] = (char)tolower((unsigned char)dot[i]); i++; }
    lo[i] = '\0';
    for (int j = 0; exts[j]; j++) if (strcmp(lo, exts[j]) == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Geometry helpers
// ---------------------------------------------------------------------------
static int iv_view_w(AppContext *ctx) { return ctx->render.view_w; }
static int iv_view_h(AppContext *ctx) { return ctx->render.view_h - ui_header_bar_h(ctx) - ui_footer_bar_h(ctx); }

// Recalculate fit_zoom from current image and view dimensions
static void iv_calc_fit(AppContext *ctx) {
    if (iv.img_w <= 0 || iv.img_h <= 0) { iv.fit_zoom = 1.0f; return; }
    float zx = (float)iv_view_w(ctx) / (float)iv.img_w;
    float zy = (float)iv_view_h(ctx) / (float)iv.img_h;
    iv.fit_zoom = (zx < zy) ? zx : zy;
    // Never upscale tiny images beyond 1:1 in fit mode — keeps pixels sharp
    if (iv.fit_zoom > 1.0f) iv.fit_zoom = 1.0f;
}

// Reset to fit-to-screen
static void iv_reset_fit(AppContext *ctx) {
    iv_calc_fit(ctx);
    iv.zoom   = iv.fit_zoom;
    iv.pan_x  = 0;
    iv.pan_y  = 0;
    iv.at_fit = true;
}

// Clamp pan so the image never drifts entirely off-screen
static void iv_clamp_pan(AppContext *ctx) {
    int dw = iv_view_w(ctx);
    int dh = iv_view_h(ctx);
    int sw = (int)((float)iv.img_w * iv.zoom);
    int sh = (int)((float)iv.img_h * iv.zoom);

    // Maximum pan: half the excess beyond the view (centred = 0)
    int max_px = sw > dw ? (sw - dw) / 2 + dw / 4 : 0;
    int max_py = sh > dh ? (sh - dh) / 2 + dh / 4 : 0;

    if (iv.pan_x < -max_px) iv.pan_x = -max_px;
    if (iv.pan_x >  max_px) iv.pan_x =  max_px;
    if (iv.pan_y < -max_py) iv.pan_y = -max_py;
    if (iv.pan_y >  max_py) iv.pan_y =  max_py;
}

// ---------------------------------------------------------------------------
// Sibling scan — collect image files in the same directory, sorted
// ---------------------------------------------------------------------------
static int iv_name_cmp(const void *a, const void *b) {
    return strcasecmp((const char *)a, (const char *)b);
}

static void iv_scan_siblings(const char *dir, const char *current_name) {
    iv.sibling_count = 0;
    iv.sibling_idx   = 0;

    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && iv.sibling_count < MAX_FILES) {
        if (e->d_name[0] == '.') continue;
        if (iv_is_image(e->d_name)) {
            copy_str(iv.siblings[iv.sibling_count], e->d_name, sizeof(iv.siblings[iv.sibling_count]));
            iv.sibling_count++;
        }
    }
    closedir(d);

    // Sort alphabetically
    qsort(iv.siblings, iv.sibling_count, 256, iv_name_cmp);

    // Find current file
    for (int i = 0; i < iv.sibling_count; i++) {
        if (strcasecmp(iv.siblings[i], current_name) == 0) {
            iv.sibling_idx = i;
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Load texture from path, update state
// ---------------------------------------------------------------------------
static void iv_load(AppContext *ctx, const char *path) {
    if (iv.tex) { SDL_DestroyTexture(iv.tex); iv.tex = NULL; }
    iv.img_w = iv.img_h = 0;
    iv.load_failed = false;

    SDL_Surface *surf = IMG_Load(path);
    if (!surf) {
        vtree_log("[imgview] IMG_Load FAILED: %s (%s)\n", path, IMG_GetError());
        iv.load_failed = true; return;
    }

    iv.img_w = surf->w;
    iv.img_h = surf->h;
    iv.tex   = SDL_CreateTextureFromSurface(ctx->render.renderer, surf);
    SDL_FreeSurface(surf);

    if (!iv.tex) { iv.load_failed = true; return; }
    iv_reset_fit(ctx);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void imgview_open(AppContext *ctx, const char *path) {
    memset(&iv, 0, sizeof(iv));
    copy_str(iv.path, path, sizeof(iv.path));

    // Split into dir + basename for sibling navigation
    const char *slash = strrchr(path, '/');
    if (slash) {
        int dlen = (int)(slash - path);
        if (dlen == 0) { iv.dir[0] = '/'; iv.dir[1] = '\0'; }
        else { strncpy(iv.dir, path, dlen); iv.dir[dlen] = '\0'; }
        iv_scan_siblings(iv.dir, slash + 1);
    } else {
        strcpy(iv.dir, ".");
        iv_scan_siblings(".", path);
    }

    iv_load(ctx, path);
    vtree_log("[imgview] opened: %s  %dx%d  siblings=%d  zoom=fit%s\n",
              path, iv.img_w, iv.img_h, iv.sibling_count,
              iv.load_failed ? "  [LOAD FAILED]" : "");
    ctx->explorer.current_mode = MODE_VIEW_IMAGE;
}

void imgview_close(AppContext *ctx) {
    (void)ctx;
    if (iv.tex) { SDL_DestroyTexture(iv.tex); iv.tex = NULL; }
}

// Navigate to sibling by delta (-1 = prev, +1 = next)
static void iv_nav_sibling(AppContext *ctx, int delta) {
    if (iv.sibling_count < 2) return;
    iv.sibling_idx = (iv.sibling_idx + delta + iv.sibling_count) % iv.sibling_count;
    char new_path[MAX_PATH];
    join_path(new_path, iv.dir, iv.siblings[iv.sibling_idx]);
    copy_str(iv.path, new_path, sizeof(iv.path));
    iv_load(ctx, new_path);   // resets zoom/pan via iv_reset_fit
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
#define IV_PAN_STEP   24    // pixels per d-pad repeat at 1× zoom, at 640x480 (scaled with ui_len)
#define IV_ZOOM_STEP  0.25f // zoom increment per L1/R1 press
#define IV_ZOOM_MIN   0.25f
#define IV_ZOOM_MAX   8.0f

void imgview_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now) {
    (void)now;

    if (btn == ctx->config.cfg.k_back) {
        ctx->explorer.current_mode = MODE_EXPLORER;
        return;
    }

    // Mark (Select) — reset to fit
    if (btn == ctx->config.cfg.k_mark) {
        iv_reset_fit(ctx);
        return;
    }

    // A — toggle 1:1 vs fit
    if (btn == ctx->config.cfg.k_confirm) {
        if (iv.at_fit) {
            iv.zoom   = 1.0f;
            iv.pan_x  = 0;
            iv.pan_y  = 0;
            iv.at_fit = false;
        } else {
            iv_reset_fit(ctx);
        }
        return;
    }

    // Y — zoom in
    if (btn == SDL_CONTROLLER_BUTTON_Y) {
        float nz = iv.zoom + IV_ZOOM_STEP;
        if (nz > IV_ZOOM_MAX) nz = IV_ZOOM_MAX;
        iv.zoom   = nz;
        iv.at_fit = false;
        iv_clamp_pan(ctx);
        return;
    }

    // X — zoom out
    if (btn == SDL_CONTROLLER_BUTTON_X) {
        float nz = iv.zoom - IV_ZOOM_STEP;
        if (nz < IV_ZOOM_MIN) nz = IV_ZOOM_MIN;
        iv.zoom   = nz;
        iv.at_fit = (iv.zoom == iv.fit_zoom);
        iv_clamp_pan(ctx);
        return;
    }

    // L1 / R1 — prev / next image
    if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
        if (iv.sibling_count > 1) iv_nav_sibling(ctx, -1);
        return;
    }
    if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
        if (iv.sibling_count > 1) iv_nav_sibling(ctx, +1);
        return;
    }

    // D-pad — pan (step scales with zoom so it feels consistent)
    // (a zoom that is not a positive finite number would make the division meaningless)
    const float zoom = (iv.zoom > 0.0f && iv.zoom < 1.0e6f) ? iv.zoom : 1.0f;
    float fstep = (float)ui_len(ctx, IV_PAN_STEP) / zoom;
    if (fstep > (float)(1 << 20)) fstep = (float)(1 << 20);          // (a tiny zoom: keep the int cast defined)
    int step = (int)fstep;
    if (step < ui_len(ctx, 4)) step = ui_len(ctx, 4);

    int old_x = iv.pan_x, old_y = iv.pan_y;
    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    iv.pan_y += step;
    if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  iv.pan_y -= step;
    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  iv.pan_x += step;
    if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) iv.pan_x -= step;
    iv_clamp_pan(ctx);
    if (iv.pan_x != old_x || iv.pan_y != old_y) iv.at_fit = false;
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void imgview_draw(AppContext *ctx) {
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.bg.r, ctx->config.cfg.theme.bg.g, ctx->config.cfg.theme.bg.b, 255);
    SDL_RenderClear(ctx->render.renderer);

    int head_h = ui_header_bar_h(ctx);
    int view_y = head_h;
    int vw     = iv_view_w(ctx);
    int vh     = iv_view_h(ctx);

    // ── Header ───────────────────────────────────────────────────────────────
    // Basename (accent), dimensions + zoom at the right (dim) and, when there are several
    // images, the sibling counter ("3 / 12") centred
    const char *bname = strrchr(iv.path, '/');
    bname = bname ? bname + 1 : iv.path;
    char info[64] = "", nav[32] = "";
    if (!iv.load_failed && iv.img_w > 0) {
        int zoom_pct = (int)(iv.zoom * 100.0f + 0.5f);
        snprintf(info, sizeof(info), "%dx%d  %d%%", iv.img_w, iv.img_h, zoom_pct);
    }
    if (iv.sibling_count > 1) snprintf(nav, sizeof(nav), "%d / %d", iv.sibling_idx + 1, iv.sibling_count);
    ui_flat_page_header(ctx, 0, head_h, ctx->render.view_w, bname, NULL, info[0] ? info : NULL, nav[0] ? nav : NULL);

    // ── Image area ────────────────────────────────────────────────────────────
    if (iv.load_failed || !iv.tex) {
        const char *msg = iv.load_failed ? tr("ImgView_LoadFailed") : tr("ImgView_NoImage");
        int mw = 0;
        if (ctx->render.font_list) TTF_SizeText(ctx->render.font_list, msg, &mw, NULL);
        draw_txt(ctx->render.font_list, msg,
                 (ctx->render.view_w - mw) / 2,
                 ui_text_y_role(ctx, UI_FONT_LIST, view_y, vh),
                 ctx->config.cfg.theme.text_disabled);
    } else {
        // Compute scaled dimensions
        int sw = (int)((float)iv.img_w * iv.zoom);
        int sh = (int)((float)iv.img_h * iv.zoom);

        // Centre in view, then apply pan
        int dx = (vw - sw) / 2 + iv.pan_x;
        int dy = view_y + (vh - sh) / 2 + iv.pan_y;

        SDL_Rect dst = { dx, dy, sw, sh };

        // Clip to image area so it doesn't bleed into header/footer
        SDL_Rect clip = { 0, view_y, vw, vh };
        SDL_RenderSetClipRect(ctx->render.renderer, &clip);
        SDL_RenderCopy(ctx->render.renderer, iv.tex, NULL, &dst);
        SDL_RenderSetClipRect(ctx->render.renderer, NULL);

        // Thin border around image when smaller than view (helps on dark images)
        if (sw < vw || sh < vh) {
            SDL_Color edge = ctx->config.cfg.theme.text_disabled;
            edge.a = 80;
            const int bt = ui_len(ctx, 1);
            SDL_Rect border = { dx - bt, dy - bt, sw + 2 * bt, sh + 2 * bt };
            ui_draw_border(ctx, &border, bt, edge);
        }
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    // The hint line with key badges.  Each badge is the button the handler really tests (L1/R1 for the
    // previous and next image, Y and X for zoom, the confirm button for 1:1, the mark button for Fit),
    // shown with its current label; a badge that cannot be shown (--keyb without a label) hides its
    // segment.  Image navigation is offered only when the folder has several images; the zoom keys stay
    // when the line is too narrow, the rest go from the left.
    // (no image to zoom, as when it failed to load: no Zoom, 1:1 or Fit; the folder's other images can still be browsed)
    const bool multi = iv.sibling_count > 1;
    const bool have_image = !iv.load_failed && iv.tex;
    const char *hint_key = !have_image ? (multi ? "Hint_Img_Browse" : NULL)
                         : iv.at_fit ? (multi ? "Hint_Img_FitMulti" : "Hint_Img_Fit")
                                     : (multi ? "Hint_Img_ZoomedMulti" : "Hint_Img_Zoomed");
    const HintSpec hs = { hint_key ? tr(hint_key) : "", NULL, { have_image ? HINT_PROT_IMG : HINT_PROT_IMG_BROWSE, false, false }, false };
    ui_draw_footer_hints(ctx, &hs, ui_len(ctx, 8), ctx->render.view_w, ctx->render.view_h, 0);
}
