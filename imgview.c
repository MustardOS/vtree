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
//   X              zoom out (−25% per press, down to 25% or, if smaller, fit)
//                  (a zoom step that would pass the fit size stops at it)
//   k_confirm      toggle 1:1 (actual pixels) vs fit-to-screen
//   k_mark         reset to fit-to-screen
//   k_back         close, return to explorer
//
// Large images: PNG, JPEG, BMP, GIF, TGA, PNM, QOI and WebP of more than
// IMG_PROBE_MAX_PIXELS are refused from their header, and anything decoded that
// is bigger than IV_KEEP_PIXELS or than the renderer's texture limit is kept
// downscaled.  The header, zoom and pan always go by the original size.
// SVG (told by content, as SDL_image tells it) is refused above IV_SVG_MAX_BYTES
// and otherwise rasterised into an IV_SVG_BOX square, whose result then counts as
// the original size.
// -----------------------------------------------------------------------------
#include "imgview.h"
#include "dialogs.h"
#include "fileop.h"
#include "icons.h"
#include "img_probe.h"
#include "img_scale.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_draw.h"
#include <SDL2/SDL_image.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <math.h>

// Why an image was not decoded
typedef enum {
    IV_NOT_REFUSED,
    IV_TOO_MANY_PIXELS,
    IV_SVG_TOO_BIG          // the file, in bytes
} IvRefusal;

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef struct {
    char        path[MAX_PATH];
    char        dir[MAX_PATH];      // directory containing the file
    SDL_Texture *tex;
    int         img_w, img_h;       // original image dimensions in pixels (the texture may be smaller)
    bool        load_failed;
    IvRefusal   refused;            // refused as too large (load_failed is set too)

    // Zoom — stored as a rational: zoom_num/zoom_den.
    // At fit-to-screen both values are set to match the fit factor.
    // We track a float for simplicity and snap to nice percentages.
    float       zoom;               // current zoom factor (1.0 = 100%)
    float       fit_zoom;           // zoom that makes image fill the view

    // Pan offsets (pixels in image space, positive = panned right/down)
    int         pan_x, pan_y;

    bool        at_fit;             // true when zoom == fit_zoom (reset state)

    // Sibling image navigation
    char      **siblings;           // basenames of image files in dir; array and names owned
    int         sibling_count;
    int         sibling_cap;
    int         sibling_idx;        // index of current file in siblings[]
} ImgViewState;

static ImgViewState iv;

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
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void iv_free_siblings(void) {
    for (int i = 0; i < iv.sibling_count; i++) free(iv.siblings[i]);
    free(iv.siblings);
    iv.siblings      = NULL;
    iv.sibling_count = iv.sibling_cap = iv.sibling_idx = 0;
}

// Append a copy of name; false if it cannot be stored, leaving the list as it was
static bool iv_add_sibling(const char *name) {
    if (iv.sibling_count == iv.sibling_cap) {
        if (iv.sibling_cap > INT_MAX / 2) return false;
        const int cap = iv.sibling_cap ? iv.sibling_cap * 2 : 32;
        if ((size_t)cap > SIZE_MAX / sizeof(*iv.siblings)) return false;
        char **grown = realloc(iv.siblings, (size_t)cap * sizeof(*iv.siblings));
        if (!grown) return false;
        iv.siblings    = grown;
        iv.sibling_cap = cap;
    }
    char *copy = strdup(name);
    if (!copy) return false;
    iv.siblings[iv.sibling_count++] = copy;
    return true;
}

static void iv_scan_siblings(AppContext *ctx, const char *dir, const char *current_name) {
    iv_free_siblings();

    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !is_image_file(ctx, e->d_name)) continue;
        if (!iv_add_sibling(e->d_name)) {
            // A partial list could leave out the current image, so keep none
            vtree_log("[imgview] out of memory listing %s; previous/next disabled\n", dir);
            iv_free_siblings();
            break;
        }
    }
    closedir(d);
    if (iv.sibling_count == 0) return;

    // Sort alphabetically
    qsort(iv.siblings, (size_t)iv.sibling_count, sizeof(*iv.siblings), iv_name_cmp);

    // Find current file
    for (int i = 0; i < iv.sibling_count; i++) {
        if (strcasecmp(iv.siblings[i], current_name) == 0) {
            iv.sibling_idx = i;
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------
#define IV_KEEP_PIXELS (4u * 1024u * 1024u)     // larger images are kept downscaled to this

static size_t iv_read_at(void *user, uint64_t offset, void *buf, size_t n) {
    SDL_RWops *rw = user;
    if (offset > INT64_MAX || SDL_RWseek(rw, (Sint64)offset, RW_SEEK_SET) < 0) return 0;
    return SDL_RWread(rw, buf, 1, n);
}

#define IV_SVG_MAX_BYTES (4u * 1024u * 1024u)
#define IV_SVG_BOX       2048

// Rasterise the SVG at the start of rw.  It is read into a bounded buffer and
// parsed from there, so that the bytes counted are the bytes parsed.
static SDL_Surface *iv_decode_svg(SDL_RWops *rw, const char *path, IvRefusal *refused) {
    Uint8 *data = malloc(IV_SVG_MAX_BYTES + 1);     // one more, to see that there is more
    if (!data) {
        vtree_log("[imgview] out of memory reading %s\n", path);
        return NULL;
    }
    size_t len = 0, got;
    while (len <= IV_SVG_MAX_BYTES && (got = SDL_RWread(rw, data + len, 1, IV_SVG_MAX_BYTES + 1 - len)) > 0)
        len += got;

    SDL_Surface *surf = NULL;
    if (len > IV_SVG_MAX_BYTES) {
        vtree_log("[imgview] refused, SVG file too large: %s\n", path);
        *refused = IV_SVG_TOO_BIG;
    } else {
        // Both dimensions are given, so that the result is bounded by the box
        // whatever the shape of the drawing
        SDL_RWops *mem = SDL_RWFromConstMem(data, (int)len);
        if (mem) {
            surf = IMG_LoadSizedSVG_RW(mem, IV_SVG_BOX, IV_SVG_BOX);
            SDL_RWclose(mem);
        }
        if (!surf) {
            vtree_log("[imgview] decode FAILED: %s (%s)\n", path, IMG_GetError());
        } else if (surf->w <= 0 || surf->h <= 0) {
            vtree_log("[imgview] empty image: %s\n", path);
            SDL_FreeSurface(surf);
            surf = NULL;
        }
    }
    free(data);
    return surf;
}

// Decode path, unless it is too large (*refused) or its header cannot be read.
// The header is probed and the image decoded through the same open file, by the
// loader for the probed format, so that the size checked is the size used.
static SDL_Surface *iv_decode(const char *path, IvRefusal *refused) {
    *refused = IV_NOT_REFUSED;
    SDL_RWops *rw = SDL_RWFromFile(path, "rb");
    if (!rw) {
        vtree_log("[imgview] cannot open %s (%s)\n", path, SDL_GetError());
        return NULL;
    }

    // As IMG_Load does it: the extension is the type, and alone selects TGA
    const char *dot = strrchr(path, '.');
    const char *ext = dot ? dot + 1 : NULL;
    ImgInfo info;
    const ImgProbeResult probed = img_probe(iv_read_at, rw, ext && strcasecmp(ext, "tga") == 0, &info);

    // SDL_image tries SVG before WebP, QOI and the formats not probed here, so a
    // file of those that it would take for SVG must go the SVG way
    const bool may_be_svg = info.format == IMG_FMT_UNKNOWN || info.format == IMG_FMT_WEBP
                         || info.format == IMG_FMT_QOI;

    SDL_Surface *surf = NULL;
    if (SDL_RWseek(rw, 0, RW_SEEK_SET) != 0) {
        vtree_log("[imgview] cannot rewind %s\n", path);
    } else if (may_be_svg && IMG_isSVG(rw)) {       // (leaves the position where it was)
        surf = iv_decode_svg(rw, path, refused);
    } else if (probed == IMG_PROBE_BAD) {
        vtree_log("[imgview] unreadable image header: %s\n", path);
    } else if (probed == IMG_PROBE_OK && img_probe_too_large(info.width, info.height)) {
        vtree_log("[imgview] refused, too large: %s (%ux%u)\n", path, (unsigned)info.width, (unsigned)info.height);
        *refused = IV_TOO_MANY_PIXELS;
    } else {
        switch (info.format) {
        case IMG_FMT_PNG:     surf = IMG_LoadPNG_RW(rw); break;
        case IMG_FMT_JPEG:    surf = IMG_LoadJPG_RW(rw); break;
        case IMG_FMT_BMP:     surf = IMG_LoadBMP_RW(rw); break;
        case IMG_FMT_GIF:     surf = IMG_LoadGIF_RW(rw); break;
        case IMG_FMT_TGA:     surf = IMG_LoadTGA_RW(rw); break;
        case IMG_FMT_PNM:     surf = IMG_LoadPNM_RW(rw); break;
        case IMG_FMT_QOI:     surf = IMG_LoadQOI_RW(rw); break;
        case IMG_FMT_WEBP:    surf = IMG_LoadWEBP_RW(rw); break;
        case IMG_FMT_UNKNOWN: surf = IMG_LoadTyped_RW(rw, 0, ext); break;    // not bounded before decoding
        }
        if (!surf) vtree_log("[imgview] decode FAILED: %s (%s)\n", path, IMG_GetError());
    }
    SDL_RWclose(rw);
    return surf;
}

// One row of any surface as RGBA bytes.  A blit, not SDL_ConvertPixels, because it
// honours palettes and colour keys; so no second full-size copy is made.
typedef struct {
    SDL_Surface *src;
    SDL_Surface *line;      // src->w x 1, RGBA32
} IvRows;

static int iv_row(void *user, int y, uint8_t *row) {
    const IvRows *r = user;
    SDL_Rect from = { 0, y, r->src->w, 1 };
    // (cleared first: pixels matching the colour key are skipped, and so stay transparent)
    if (SDL_FillRect(r->line, NULL, 0) != 0 || SDL_BlitSurface(r->src, &from, r->line, NULL) != 0) return 0;
    memcpy(row, r->line->pixels, (size_t)r->src->w * 4);
    return 1;
}

// The surface to make the texture from: surf itself if small enough, else a
// downscaled copy.  Takes ownership of surf; NULL if the copy cannot be made.
static SDL_Surface *iv_shrink(AppContext *ctx, SDL_Surface *surf) {
    SDL_RendererInfo ri;
    int max_w = 0, max_h = 0;       // 0: no limit reported
    if (SDL_GetRendererInfo(ctx->render.renderer, &ri) == 0) {
        max_w = ri.max_texture_width;
        max_h = ri.max_texture_height;
    }
    int w, h;
    img_scale_target(surf->w, surf->h, IV_KEEP_PIXELS, max_w, max_h, &w, &h);
    if (w == surf->w && h == surf->h) return surf;

    SDL_Surface *out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
    IvRows rows = { surf, SDL_CreateRGBSurfaceWithFormat(0, surf->w, 1, 32, SDL_PIXELFORMAT_RGBA32) };
    const bool ok = out && rows.line
        && SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_NONE) == 0      // copy alpha, do not blend
        && img_scale_area(surf->w, surf->h, iv_row, &rows, out->pixels, w, h, (size_t)out->pitch);
    if (!ok) {
        vtree_log("[imgview] cannot downscale %dx%d to %dx%d (%s)\n", surf->w, surf->h, w, h, SDL_GetError());
        SDL_FreeSurface(out);
        out = NULL;
    }
    SDL_FreeSurface(rows.line);
    SDL_FreeSurface(surf);
    return out;
}

// ---------------------------------------------------------------------------
// Load texture from path, update state
// ---------------------------------------------------------------------------
static void iv_load(AppContext *ctx, const char *path) {
    if (iv.tex) { SDL_DestroyTexture(iv.tex); iv.tex = NULL; }
    iv.img_w = iv.img_h = 0;
    iv.load_failed = false;

    SDL_Surface *surf = iv_decode(path, &iv.refused);
    if (iv.refused != IV_NOT_REFUSED) {
        char text[DIALOGS_MESSAGE_MAX];
        if (iv.refused == IV_SVG_TOO_BIG)
            snprintf(text, sizeof(text), tr("ImgView_SvgTooLargeText"), (int)(IV_SVG_MAX_BYTES / (1024u * 1024u)));
        else
            snprintf(text, sizeof(text), tr("ImgView_TooLargeText"), (int)(IMG_PROBE_MAX_PIXELS / 1000000u));
        dialogs_message_open(ctx, tr("ImgView_TooLarge"), text);
    }
    if (!surf) { iv.load_failed = true; return; }

    const int w = surf->w, h = surf->h;
    surf = iv_shrink(ctx, surf);
    if (!surf) { iv.load_failed = true; return; }

    iv.tex = SDL_CreateTextureFromSurface(ctx->render.renderer, surf);
    SDL_FreeSurface(surf);
    if (!iv.tex) {
        vtree_log("[imgview] no texture for %s (%s)\n", path, SDL_GetError());
        iv.load_failed = true; return;
    }
    iv.img_w = w;
    iv.img_h = h;
    iv_reset_fit(ctx);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void imgview_open(AppContext *ctx, const char *path) {
    imgview_close(ctx);
    memset(&iv, 0, sizeof(iv));
    copy_str(iv.path, path, sizeof(iv.path));

    // Split into dir + basename for sibling navigation
    const char *slash = strrchr(path, '/');
    if (slash) {
        int dlen = (int)(slash - path);
        if (dlen == 0) { iv.dir[0] = '/'; iv.dir[1] = '\0'; }
        else { strncpy(iv.dir, path, dlen); iv.dir[dlen] = '\0'; }
        iv_scan_siblings(ctx, iv.dir, slash + 1);
    } else {
        strcpy(iv.dir, ".");
        iv_scan_siblings(ctx, ".", path);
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
    iv_free_siblings();
}

// Back to the explorer, releasing the image and the list
static void iv_leave(AppContext *ctx) {
    imgview_close(ctx);
    ctx->explorer.current_mode = MODE_EXPLORER;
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
#define IV_ZOOM_STEP  0.25f // zoom increment per Y/X press
#define IV_ZOOM_MIN   0.25f
#define IV_ZOOM_MAX   8.0f
#define IV_ZOOM_SNAP  0.001f // closer to the fit zoom than this is the fit zoom

// One zoom step up or down.  A step that reaches or would pass the fit zoom stops
// there, so that stepping one way and back returns exactly to fit.
static void iv_zoom_step(AppContext *ctx, float step) {
    float nz = iv.zoom + step;
    // (a large image fits below the minimum: zooming out must not then zoom in)
    const float zmin = iv.fit_zoom < IV_ZOOM_MIN ? iv.fit_zoom : IV_ZOOM_MIN;
    if (nz > IV_ZOOM_MAX) nz = IV_ZOOM_MAX;
    if (nz < zmin)        nz = zmin;

    if (fabsf(nz - iv.fit_zoom) < IV_ZOOM_SNAP || (iv.zoom - iv.fit_zoom) * (nz - iv.fit_zoom) < 0.0f) {
        iv_reset_fit(ctx);
        return;
    }
    iv.zoom   = nz;
    iv.at_fit = false;
    iv_clamp_pan(ctx);
}

void imgview_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now) {
    (void)now;

    if (dialogs_dismiss(ctx)) return;       // the "too large" box takes the press

    if (btn == ctx->config.cfg.k_back) {
        iv_leave(ctx);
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
        iv_zoom_step(ctx, IV_ZOOM_STEP);
        return;
    }

    // X — zoom out
    if (btn == SDL_CONTROLLER_BUTTON_X) {
        iv_zoom_step(ctx, -IV_ZOOM_STEP);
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

void imgview_handle_repeat(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now) {
    // Only a fresh press may dismiss a message box, not a button still held
    if (!dialogs_message_is_active(ctx)) imgview_handle_button(ctx, btn, now);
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
        const char *msg = iv.refused != IV_NOT_REFUSED ? tr("ImgView_TooLarge")
                        : iv.load_failed ? tr("ImgView_LoadFailed") : tr("ImgView_NoImage");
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

    dialogs_editor_draw(ctx);       // the message box, if shown
}
