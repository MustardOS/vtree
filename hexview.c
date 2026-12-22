// hexview.c — hex viewer / editor for vTree
// -----------------------------------------------------------------------------
// Layout:
//
//   header:   filename | offset | short values
//   column:   OFFSET  00 01 02...0F  |  ASCII/unicode text (RIGHT-aligned)
//   footer:   mode hints
//
// The ASCII/text panel is pinned to the RIGHT edge of the screen so that on
// wider / higher-resolution displays the hex grid fills the left side and the
// text panel always reads cleanly at the right margin.  The hex grid itself is
// left-anchored from the offset column as before.
//
// Gamepad controls (READ mode):
//   D-pad Up/Dn        move cursor ±16 bytes (one row)
//   D-pad Left/Right   move cursor ±1 byte
//   L1 / R1            page up / page down (±16 rows = 256 bytes)
//   A                  enter EDIT mode
//   Select (mark)      enter GOTO mode
//   Start              save file in-place
//   B                  close, return to explorer
//
// EDIT mode:
//   Up/Dn   +1 / -1  (ones place)
//   Left     -16      (sixteens place)
//   Right    +16      (sixteens place)
//   A        write buffer byte at cursor, exit edit mode
//   B        cancel edit
//
// GOTO mode:
//   Up/Dn   +1 / -1 to target address
//   Left     -16
//   Right    +16
//   A        jump to address
//   B        cancel
// -----------------------------------------------------------------------------

#include "hexview.h"
#include "dialogs.h"
#include "fileop.h"
#include "fonts.h"
#include "keyboard.h"
#include "lang.h"
#include "render.h"
#include "ui_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
#define HV_COLS        16   // bytes per row
#define HV_MAX_SIZE   (16 * 1024 * 1024)  // 16 MB hard cap

// Right-side margin between the last ASCII char and the screen edge (6 px at 640x480)
#define HV_ASCII_MARGIN(ctx) ui_len((ctx), 6)
// Extra gap between the offset label column and the first hex cell (14 px at 640x480)
#define HV_HEX_GAP(ctx) ui_len((ctx), 14)

// ---------------------------------------------------------------------------
// Color coding
// ---------------------------------------------------------------------------
typedef enum {
    HC_ZERO, HC_CTRL, HC_SPACE, HC_PUNCT, HC_DIGIT,
    HC_LETTER, HC_HIGH, HC_FULL, HC_CURSOR, HC_COUNT
} HexColor;

static SDL_Color hv_color(AppContext *ctx, HexColor c) {
    switch (c) {
    case HC_ZERO:   return ctx->config.cfg.theme.hex_zero;
    case HC_CTRL:   return ctx->config.cfg.theme.hex_ctrl;
    case HC_SPACE:  return ctx->config.cfg.theme.hex_space;
    case HC_PUNCT:  return ctx->config.cfg.theme.hex_punct;
    case HC_DIGIT:  return ctx->config.cfg.theme.hex_digit;
    case HC_LETTER: return ctx->config.cfg.theme.hex_letter;
    case HC_HIGH:   return ctx->config.cfg.theme.hex_high;
    case HC_FULL:   return ctx->config.cfg.theme.hex_full;
    case HC_CURSOR: { SDL_Color cur = ctx->config.cfg.theme.highlight_bg; cur.a=255; return cur; }
    default:        return ctx->config.cfg.theme.text;
    }
}

static HexColor hv_classify(unsigned char b) {
    if (b == 0x00)             return HC_ZERO;
    if (b <  0x20)             return HC_CTRL;
    if (b == 0x20)             return HC_SPACE;
    if (b <  0x30)             return HC_PUNCT;
    if (b <  0x3A)             return HC_DIGIT;
    if (b <  0x41)             return HC_PUNCT;
    if (b <  0x5B)             return HC_LETTER;
    if (b <  0x61)             return HC_PUNCT;
    if (b <  0x7B)             return HC_LETTER;
    if (b <  0x80)             return HC_PUNCT;
    if (b == 0xFF)             return HC_FULL;
    return HC_HIGH;
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef enum { HVM_READ, HVM_EDIT, HVM_GOTO } HexViewMode;

typedef struct {
    char           path[MAX_PATH];
    unsigned char *data;
    size_t         size;
    bool           modified;
    bool           save_failed;  // the last save did not finish: what is on disk is not known
    bool           read_only;
    bool           windowed;    // file is larger than HV_MAX_SIZE; only the first window is loaded

    int            top_row;
    int            cursor;

    HexViewMode    mode;
    int            edit_buf;
    int            goto_addr;
} HexViewState;

static HexViewState hv;

// ---------------------------------------------------------------------------
// The bundled fixed-width font (fonts_fixed_path), whatever font is selected,
// opened in hexview_open() at the size that best fills the screen width.
// hv_font == NULL (it would not open) means font_hex is used instead.
// ---------------------------------------------------------------------------
static TTF_Font *hv_font    = NULL;
static int       hv_font_pt = 0;

// Active hex font and its point size
static TTF_Font *hv_f(AppContext *ctx)  { return hv_font  ? hv_font  : ctx->render.font_hex;          }
static int       hv_pt(AppContext *ctx) { return hv_font_pt ? hv_font_pt : ctx->render.ui.font_px[UI_FONT_HEX]; }

// Total horizontal pixels required for one data row at the current font
static int hv_row_width(AppContext *ctx) {
    int ow = 0, cw = 0, aw = 0;
    TTF_Font *f = hv_f(ctx);
    if (f) {
        TTF_SizeText(f, "000000 ", &ow, NULL);
        TTF_SizeText(f, "XX ",     &cw, NULL);
        TTF_SizeText(f, "W",       &aw, NULL);
    } else {
        int pt = hv_pt(ctx);
        ow = pt * 5; cw = pt * 2; aw = pt;
    }
    return ow + HV_HEX_GAP(ctx) + HV_COLS * cw + ui_len(ctx, 3) + HV_COLS * aw + HV_ASCII_MARGIN(ctx);
}

// Open the hex viewer at the largest font size that makes the row fit view_w.
// Searches [6..font_max] pt (font_max is 48 at 640x480; 72 if it is not known) regardless of the hex size in use (render.ui.font_px[UI_FONT_HEX], kept only as a
// fallback for cases where the font file cannot be opened).
static void hv_autofit(AppContext *ctx) {
    if (hv_font) {
        TTF_CloseFont(hv_font); hv_font = NULL; hv_font_pt = 0;
        destroy_glyph_cache();            // cached glyphs may be keyed on the closed handle
    }
    char path[MAX_PATH];
    if (!fonts_fixed_path(ctx, path, sizeof(path))) return;

    int lo = 6, hi = ctx->render.ui.font_max > lo ? ctx->render.ui.font_max : 72, best_pt = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        TTF_Font *tf = TTF_OpenFont(path, mid);
        if (!tf) { hi = mid - 1; continue; }

        // Temporarily install the test font so hv_row_width() measures it
        hv_font = tf; hv_font_pt = mid;
        int total = hv_row_width(ctx);
        TTF_CloseFont(tf); hv_font = NULL; hv_font_pt = 0;

        if (total <= ctx->render.view_w) { best_pt = mid; lo = mid + 1; }
        else                       { hi = mid - 1;                 }
    }

    // Opened even at the configured size: font_hex is the selected font, not this one
    const int use_pt = best_pt > 0 ? best_pt : ctx->render.ui.font_px[UI_FONT_HEX];
    hv_font = TTF_OpenFont(path, use_pt);
    hv_font_pt = hv_font ? use_pt : 0;
    if (!hv_font) vtree_log("[hexview] font load FAILED: %s: %s\n", path, TTF_GetError());
    vtree_log("[hexview] auto-fit: configured=%dpt  best-fit=%dpt  using=%dpt\n",
              ctx->render.ui.font_px[UI_FONT_HEX], use_pt,
              hv_font ? hv_font_pt : ctx->render.ui.font_px[UI_FONT_HEX]);
}

// ---------------------------------------------------------------------------
// Geometry helpers — all derived from hv_f() metrics
// ---------------------------------------------------------------------------

// Row heights for the two header sub-strips
static int hv_info_h(AppContext *ctx)  { return ctx->render.ui.font_px[UI_FONT_HEADER] + ui_len(ctx, 12); }
static int hv_clab_h(AppContext *ctx)  { return ctx->render.ui.font_px[UI_FONT_FOOTER] + ui_len(ctx, 6);  }
static int hv_head_h(AppContext *ctx)  { return hv_info_h(ctx) + hv_clab_h(ctx);         }
static int hv_foot_h(AppContext *ctx)  { return ui_footer_bar_h(ctx);                          }
static int hv_row_h(AppContext *ctx)   { return (hv_f(ctx) ? TTF_FontHeight(hv_f(ctx)) : hv_pt(ctx)) + ui_len(ctx, 4); }

static int hv_visible(AppContext *ctx) {
    // At least one row, however large the fonts are for the screen (callers divide by
    // and scroll in rows)
    const int rows = (ctx->render.view_h - hv_head_h(ctx) - hv_foot_h(ctx)) / hv_row_h(ctx);
    return rows < 1 ? 1 : rows;
}

// Width of "XX " in the active hex font
static int hv_cell_w(AppContext *ctx) {
    if (!hv_f(ctx)) return hv_pt(ctx) * 2;
    int w = 0; TTF_SizeText(hv_f(ctx), "XX ", &w, NULL);
    return w;
}

// Width of "000000 " (offset label)
static int hv_off_w(AppContext *ctx) {
    if (!hv_f(ctx)) return hv_pt(ctx) * 5;
    int w = 0; TTF_SizeText(hv_f(ctx), "000000 ", &w, NULL);
    return w;
}

// Width of one ASCII glyph cell — measured with "W" (widest typical char)
static int hv_ascii_cw(AppContext *ctx) {
    if (!hv_f(ctx)) return hv_pt(ctx);
    int w = 0; TTF_SizeText(hv_f(ctx), "W", &w, NULL);
    return w;
}

// X where hex data starts — extra gap after the OFFSET label for visual breathing room
static int hv_hex_x(AppContext *ctx) { return hv_off_w(ctx) + HV_HEX_GAP(ctx); }

// ── ASCII panel geometry — RIGHT-anchored ────────────────────────────────────
// The text panel sits flush against the right edge with a small margin.
// ascii_x is computed so that (ascii_x + HV_COLS*acw + HV_ASCII_MARGIN) == view_w.
static int hv_ascii_x(AppContext *ctx) {
    return ctx->render.view_w - HV_COLS * hv_ascii_cw(ctx) - HV_ASCII_MARGIN(ctx);
}

// Separator line between hex grid and ASCII panel: sits just left of ascii_x
static int hv_sep_x(AppContext *ctx) { return hv_ascii_x(ctx) - ui_len(ctx, 3); }

static void hv_clamp_scroll(AppContext *ctx) {
    int vis = hv_visible(ctx);
    int cur_row = hv.cursor / HV_COLS;
    if (cur_row < hv.top_row)
        hv.top_row = cur_row;
    if (cur_row >= hv.top_row + vis)
        hv.top_row = cur_row - vis + 1;
    if (hv.top_row < 0) hv.top_row = 0;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void hexview_open(AppContext *ctx, const char *path) {
    hexview_close(ctx);
    copy_str(hv.path, path, sizeof(hv.path));
    hv.mode     = HVM_READ;
    hv.top_row  = 0;
    hv.cursor   = 0;

    FILE *f = fopen(path, "rb");
    if (!f) {
        vtree_log("[hexview] open FAILED: %s (errno %d: %s)\n", path, errno, strerror(errno));
        hv.read_only = true;
        ctx->explorer.current_mode = MODE_VIEW_HEX;
        return;
    }
    fseeko(f, 0, SEEK_END);
    off_t fsz = ftello(f);       // 64-bit with _FILE_OFFSET_BITS=64 (correct on armhf)
    rewind(f);
    if (fsz < 0) fsz = 0;        // non-seekable / ftello error
    // Files larger than the window are loaded as just the first HV_MAX_SIZE
    // bytes. Saving is in place (pwrite), so the untouched tail is preserved.
    hv.windowed = (fsz > HV_MAX_SIZE);
    if (fsz > HV_MAX_SIZE) fsz = HV_MAX_SIZE;

    hv.data = malloc(fsz + 1);
    if (!hv.data) { fclose(f); ctx->explorer.current_mode = MODE_VIEW_HEX; return; }
    hv.size = fread(hv.data, 1, fsz, f);
    fclose(f);

    hv.read_only = (access(path, W_OK) != 0);

    vtree_log("[hexview] opened: %s  size=%zu bytes%s\n",
              path, hv.size, hv.read_only ? "  [read-only]" : "");

    hv_autofit(ctx);   // choose the largest font size that fills screen width

    ctx->explorer.current_mode = MODE_VIEW_HEX;
}

void hexview_close(AppContext *ctx) {
    (void)ctx;
    free(hv.data);
    memset(&hv, 0, sizeof(hv));
    if (hv_font) {
        TTF_CloseFont(hv_font); hv_font = NULL; hv_font_pt = 0;
        destroy_glyph_cache();            // cached glyphs may be keyed on the closed handle
    }
}

// Back to the explorer, releasing the buffer and the font; unsaved changes are
// lost, so the callers ask first
static void hv_leave(AppContext *ctx) {
    hexview_close(ctx);
    ctx->explorer.current_mode = MODE_EXPLORER;
}

static bool hv_save(void) {
    if (!hv.data) return false;
    // This editor only overwrites bytes; it never changes the file's length.
    // So we patch the loaded window in place with pwrite and never touch bytes
    // past hv.size. For files larger than the window this preserves the
    // untouched tail (the old fopen("wb") truncated the file to the window),
    // and it writes only the window — minimal IO regardless of total size.
    int fd = open(hv.path, O_WRONLY);   // no O_TRUNC: keep everything past hv.size
    if (fd < 0) {
        vtree_log("[hexview] save FAILED (open): %s (errno %d: %s)\n", hv.path, errno, strerror(errno));
        return false;
    }
    size_t off = 0;
    bool   ok  = true;
    while (off < hv.size) {
        ssize_t w = pwrite(fd, hv.data + off, hv.size - off, (off_t)off);
        if (w < 0) {
            if (errno == EINTR) continue;   // interrupted before any progress — retry
            vtree_log("[hexview] save FAILED (pwrite): %s (errno %d: %s)\n", hv.path, errno, strerror(errno));
            ok = false;
            break;
        }
        off += (size_t)w;
    }
    if (ok && fsync(fd) != 0) {
        vtree_log("[hexview] save FAILED (fsync): %s (errno %d: %s)\n", hv.path, errno, strerror(errno));
        ok = false;
    }
    if (close(fd) != 0) {
        vtree_log("[hexview] save FAILED (close): %s (errno %d: %s)\n", hv.path, errno, strerror(errno));
        ok = false;
    }
    if (ok) vtree_log("[hexview] saved: %s  (%zu bytes, in place)\n", hv.path, hv.size);
    return ok;
}

// Save and, if that fails, say so.  The buffer is kept either way.
static bool hv_save_or_report(AppContext *ctx) {
    bool ok = hv_save();
    hv.save_failed = !ok;
    if (ok) hv.modified = false;
    else    dialogs_message_open(ctx, tr("Error_SaveTitle"), tr("Error_SaveFailed"));
    return ok;
}

// Whether closing now would lose something: hv_save() would change the file.
// hv.modified alone does not say so (a byte changed and put back).  A file that
// cannot be read back counts as different, and so does any after a failed save:
// reading it then shows what was written, not what reached storage.
static bool hv_has_unsaved(void) {
    if (hv.read_only || !hv.data) return false;
    if (hv.save_failed) return true;
    if (!hv.modified) return false;
    struct stat st;
    if (stat(hv.path, &st) != 0 || !S_ISREG(st.st_mode)) return true;
    FILE *f = fopen(hv.path, "rb");
    if (!f) return true;
    unsigned char got[4096];
    size_t off = 0;
    bool same = true;
    while (same && off < hv.size) {
        size_t n = hv.size - off < sizeof(got) ? hv.size - off : sizeof(got);
        same = fread(got, 1, n, f) == n && memcmp(got, hv.data + off, n) == 0;
        off += n;
    }
    fclose(f);
    return !same;
}

// The answer to the "save before closing?" prompt
static void hv_answer_unsaved(AppContext *ctx, SDL_GameControllerButton btn) {
    switch (dialogs_unsaved_handle_button(ctx, btn)) {
    case DIALOGS_UNSAVED_SAVE:
        if (hv_save_or_report(ctx)) hv_leave(ctx);
        break;
    case DIALOGS_UNSAVED_DISCARD:
        hv_leave(ctx);
        break;
    case DIALOGS_UNSAVED_CANCEL:
    case DIALOGS_UNSAVED_WAIT:
        break;
    }
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void hexview_handle_button(AppContext *ctx, SDL_GameControllerButton btn, Uint32 now) {
    (void)now;
    int sz = (int)hv.size;
    if (sz < 1) sz = 1;

    if (dialogs_dismiss(ctx)) return;  // "could not save" box
    if (dialogs_unsaved_is_active(ctx)) { hv_answer_unsaved(ctx, btn); return; }

    if (hv.mode == HVM_READ) {
        if (btn == ctx->config.cfg.k_back) {
            if (hv_has_unsaved()) dialogs_unsaved_open(ctx);
            else                  hv_leave(ctx);
            return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_START) {
            if (hv.modified && !hv.read_only) hv_save_or_report(ctx);
            return;
        }
        if (btn == ctx->config.cfg.k_confirm && !hv.read_only) {
            hv.mode = HVM_EDIT; hv.edit_buf = hv.data ? (int)hv.data[hv.cursor] : 0; return;
        }
        if (btn == ctx->config.cfg.k_mark) {
            hv.mode = HVM_GOTO; hv.goto_addr = hv.cursor; return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
            hv.cursor -= HV_COLS; if (hv.cursor < 0) hv.cursor = 0;
            hv_clamp_scroll(ctx); return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
            hv.cursor += HV_COLS; if (hv.cursor >= sz) hv.cursor = sz - 1;
            hv_clamp_scroll(ctx); return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
            hv.cursor--; if (hv.cursor < 0) hv.cursor = 0;
            hv_clamp_scroll(ctx); return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
            hv.cursor++; if (hv.cursor >= sz) hv.cursor = sz - 1;
            hv_clamp_scroll(ctx); return;
        }
        if (btn == ctx->config.cfg.k_pgup) {
            hv.cursor -= HV_COLS * hv_visible(ctx); if (hv.cursor < 0) hv.cursor = 0;
            hv_clamp_scroll(ctx); return;
        }
        if (btn == ctx->config.cfg.k_pgdn) {
            hv.cursor += HV_COLS * hv_visible(ctx); if (hv.cursor >= sz) hv.cursor = sz - 1;
            hv_clamp_scroll(ctx); return;
        }
    }
    else if (hv.mode == HVM_EDIT) {
        if (btn == ctx->config.cfg.k_back) { hv.mode = HVM_READ; return; }
        if (btn == ctx->config.cfg.k_confirm) {
            // Only a byte that actually changes marks the buffer modified
            if (hv.data && (size_t)hv.cursor < hv.size && hv.data[hv.cursor] != (unsigned char)hv.edit_buf) {
                hv.data[hv.cursor] = (unsigned char)hv.edit_buf;
                hv.modified = true;
            }
            hv.mode = HVM_READ; return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    { hv.edit_buf++;      if (hv.edit_buf > 0xFF) hv.edit_buf = 0xFF; return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  { hv.edit_buf--;      if (hv.edit_buf < 0)    hv.edit_buf = 0;    return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  { hv.edit_buf -= 16;  if (hv.edit_buf < 0)    hv.edit_buf = 0;    return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) { hv.edit_buf += 16;  if (hv.edit_buf > 0xFF) hv.edit_buf = 0xFF; return; }
    }
    else if (hv.mode == HVM_GOTO) {
        if (btn == ctx->config.cfg.k_back) { hv.mode = HVM_READ; return; }
        if (btn == ctx->config.cfg.k_confirm) {
            hv.cursor = SDL_clamp(hv.goto_addr, 0, sz - 1);
            hv_clamp_scroll(ctx); hv.mode = HVM_READ; return;
        }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP)    { hv.goto_addr++; if (hv.goto_addr >= sz) hv.goto_addr = sz - 1; return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN)  { hv.goto_addr--; if (hv.goto_addr < 0)   hv.goto_addr = 0;      return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT)  { hv.goto_addr -= 16; if (hv.goto_addr < 0)   hv.goto_addr = 0;      return; }
        if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) { hv.goto_addr += 16; if (hv.goto_addr >= sz) hv.goto_addr = sz - 1; return; }
    }
}

// ---------------------------------------------------------------------------
// Render helpers
// ---------------------------------------------------------------------------
// A rule len(1) thick (1 px at 640x480, where it is the very pixels SDL_RenderDrawLine
// drew): vertical from y0 to y1 inclusive at x, or horizontal from x0 to x1 inclusive
// whose bottom edge is at y (the colour is set by the caller)
static void hv_rule_v(AppContext *ctx, int x, int y0, int y1) {
    SDL_Rect r = { x, y0, ui_len(ctx, 1), y1 - y0 + 1 };
    SDL_RenderFillRect(ctx->render.renderer, &r);
}
static void hv_rule_h(AppContext *ctx, int x0, int x1, int y) {
    const int t = ui_len(ctx, 1);
    SDL_Rect r = { x0, y - t + 1, x1 - x0 + 1, t };
    SDL_RenderFillRect(ctx->render.renderer, &r);
}

static void hv_draw_ascii(AppContext *ctx, unsigned char b, int x, int y, SDL_Color col) {
    char buf[8];
    if (b > 0x20 && b < 0x7E) {
        buf[0] = (char)b; buf[1] = '\0';
    } else if (b > 0x80) {
        buf[0] = (char)(0xC0 + b / 0x40);
        buf[1] = (char)(0x80 + b % 0x40);
        buf[2] = '\0';
    } else if (b == 0x00) {
        buf[0] = '0'; buf[1] = '\0';
    } else if (b == 0x20) {
        buf[0] = (char)0xC2; buf[1] = (char)0xB7; buf[2] = '\0'; // U+00B7 middle dot
    } else {
        buf[0] = '.'; buf[1] = '\0';
    }
    draw_txt(hv_f(ctx), buf, x, y, col);
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void hexview_draw(AppContext *ctx) {
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.bg.r, ctx->config.cfg.theme.bg.g, ctx->config.cfg.theme.bg.b, 255);
    SDL_RenderClear(ctx->render.renderer);

    int info_h  = hv_info_h(ctx);
    int clab_h  = hv_clab_h(ctx);
    int head_h  = hv_head_h(ctx);
    int row_h   = hv_row_h(ctx);
    int vis     = hv_visible(ctx);
    int hex_x   = hv_hex_x(ctx);
    int cell_w  = hv_cell_w(ctx);
    int ascii_x = hv_ascii_x(ctx);
    int sep_x   = hv_sep_x(ctx);
    int acw     = hv_ascii_cw(ctx);

    // ── Header info row ──────────────────────────────────────────────────────
    // The Flat header: no fill, the name in the accent colour and the cursor's values dim at the right
    const int len2 = ui_len(ctx, 2), len4 = ui_len(ctx, 4), len6 = ui_len(ctx, 6);

    const char *bname = strrchr(hv.path, '/');
    bname = bname ? bname + 1 : hv.path;
    char fname_part[64];       // the markers: drawn whole after the (possibly cut) name
    snprintf(fname_part, sizeof(fname_part), "%s%s%s",
             hv.modified  ? " [mod]" : "",
             hv.read_only ? " [R/O]" : "",
             hv.windowed  ? " [first 16M]" : "");
    char vals[80] = "";
    if (hv.data && hv.size > 0 && hv.cursor < (int)hv.size) {
        unsigned char  cb = hv.data[hv.cursor];
        signed char    sb = (signed char)cb;
        unsigned short us = 0; short ss = 0;
        if (hv.cursor + 1 < (int)hv.size) {
            us = (unsigned short)(cb | ((unsigned short)hv.data[hv.cursor+1] << 8));
            ss = (short)us;
        }
        snprintf(vals, sizeof(vals), "0x%06X  u8:%u s8:%d  u16:%u s16:%d",
                 hv.cursor, cb, sb, us, ss);
    }
    ui_flat_page_header(ctx, 0, info_h, ctx->render.view_w, bname, fname_part, vals[0] ? vals : NULL, NULL);

    // ── Column-label strip ───────────────────────────────────────────────────
    int cy = info_h;
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.alt_bg.r, ctx->config.cfg.theme.alt_bg.g, ctx->config.cfg.theme.alt_bg.b, 255);
    SDL_Rect clr = {0, cy, ctx->render.view_w, clab_h};
    SDL_RenderFillRect(ctx->render.renderer, &clr);

    // OFFSET label — left-aligned with a fixed margin so it never touches
    // the separator line to its right.
    draw_txt(ctx->render.font_footer, tr("HexView_OffsetHeader"), len6,       // (6 px at 640x480)
             ui_text_y_role(ctx, UI_FONT_FOOTER, cy, clab_h),
             ctx->config.cfg.theme.text_disabled);

    // Separator after OFFSET label
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.text_disabled.r, ctx->config.cfg.theme.text_disabled.g,
        ctx->config.cfg.theme.text_disabled.b, 150);
    hv_rule_v(ctx, hex_x - len2, cy, cy + clab_h);

    // Column labels "00".."0F" — spaced to match cell_w
    for (int c = 0; c < HV_COLS; c++) {
        char lbl[4]; snprintf(lbl, sizeof(lbl), "%02X", c);
        draw_txt(ctx->render.font_footer, lbl, hex_x + c * cell_w,
                 ui_text_y_role(ctx, UI_FONT_FOOTER, cy, clab_h),
                 ctx->config.cfg.theme.text_disabled);
    }

    // "TEXT" label right-aligned in the ASCII panel
    {
        const char *txt_lbl = tr("HexView_TextHeader");
        int tw = 0;
        if (ctx->render.font_footer) TTF_SizeText(ctx->render.font_footer, txt_lbl, &tw, NULL);
        // Right-align: place so its right edge lines up with the panel's right edge
        int label_x = ctx->render.view_w - HV_ASCII_MARGIN(ctx) - tw;
        if (label_x > sep_x + len4)
            draw_txt(ctx->render.font_footer, txt_lbl, label_x,
                     ui_text_y_role(ctx, UI_FONT_FOOTER, cy, clab_h), ctx->config.cfg.theme.text_disabled);
    }

    // Separator between hex grid and ASCII panel — in the column-label strip too
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.text_disabled.r, ctx->config.cfg.theme.text_disabled.g,
        ctx->config.cfg.theme.text_disabled.b, 150);
    hv_rule_v(ctx, sep_x, cy, cy + clab_h);

    // Bottom border of header
    SDL_SetRenderDrawColor(ctx->render.renderer,
        ctx->config.cfg.theme.menu_border.r, ctx->config.cfg.theme.menu_border.g,
        ctx->config.cfg.theme.menu_border.b, 255);
    hv_rule_h(ctx, 0, ctx->render.view_w, head_h - 1);

    // ── Data rows ─────────────────────────────────────────────────────────────
    for (int r = 0; r < vis; r++) {
        int row  = hv.top_row + r;
        int base = row * HV_COLS;
        if ((size_t)base >= hv.size && hv.size > 0) break;
        int ry = head_h + r * row_h;

        // Alternating row tint
        if (r % 2 != 0) {
            SDL_SetRenderDrawColor(ctx->render.renderer,
                ctx->config.cfg.theme.alt_bg.r, ctx->config.cfg.theme.alt_bg.g, ctx->config.cfg.theme.alt_bg.b, 255);
            SDL_Rect ar = {0, ry, ctx->render.view_w, row_h};
            SDL_RenderFillRect(ctx->render.renderer, &ar);
        }

        // Offset label — left aligned, uses hex font
        char off_lbl[16]; snprintf(off_lbl, sizeof(off_lbl), "%06X", base);
        draw_txt(hv_f(ctx), off_lbl, len4, ry + len2, ctx->config.cfg.theme.marked);

        // Separator between offset and hex columns
        SDL_SetRenderDrawColor(ctx->render.renderer,
            ctx->config.cfg.theme.text_disabled.r, ctx->config.cfg.theme.text_disabled.g,
            ctx->config.cfg.theme.text_disabled.b, 80);
        hv_rule_v(ctx, hex_x - len2, ry, ry + row_h);

        // Separator between hex grid and ASCII panel
        SDL_SetRenderDrawColor(ctx->render.renderer,
            ctx->config.cfg.theme.text_disabled.r, ctx->config.cfg.theme.text_disabled.g,
            ctx->config.cfg.theme.text_disabled.b, 80);
        hv_rule_v(ctx, sep_x, ry, ry + row_h);

        // Hex bytes + ASCII panel
        for (int c = 0; c < HV_COLS; c++) {
            int idx = base + c;
            if ((size_t)idx >= hv.size) break;
            unsigned char b = hv.data[idx];
            bool is_cursor = (idx == hv.cursor);

            // ── Hex cell ────────────────────────────────────────────────────
            if (is_cursor) {
                SDL_SetRenderDrawColor(ctx->render.renderer,
                    ctx->config.cfg.theme.highlight_bg.r, ctx->config.cfg.theme.highlight_bg.g,
                    ctx->config.cfg.theme.highlight_bg.b, 255);
                SDL_Rect ch = {hex_x + c * cell_w, ry, cell_w - ui_len(ctx, 1), row_h};
                SDL_RenderFillRect(ctx->render.renderer, &ch);
            }
            char hex[4];
            if (is_cursor && hv.mode == HVM_EDIT)
                snprintf(hex, sizeof(hex), "%02X", hv.edit_buf);
            else
                snprintf(hex, sizeof(hex), "%02X", b);
            SDL_Color hcol = is_cursor ? ctx->config.cfg.theme.highlight_text : hv_color(ctx, hv_classify(b));
            draw_txt(hv_f(ctx), hex, hex_x + c * cell_w, ry + len2, hcol);

            // ── ASCII cell — right-aligned panel ────────────────────────────
            int ax = ascii_x + c * acw;
            if (ax + acw <= ctx->render.view_w) {
                if (is_cursor) {
                    SDL_SetRenderDrawColor(ctx->render.renderer,
                        ctx->config.cfg.theme.highlight_bg.r, ctx->config.cfg.theme.highlight_bg.g,
                        ctx->config.cfg.theme.highlight_bg.b, 255);
                    SDL_Rect ac = {ax, ry, acw, row_h};
                    SDL_RenderFillRect(ctx->render.renderer, &ac);
                }
                hv_draw_ascii(ctx, b, ax, ry + len2,
                              is_cursor ? ctx->config.cfg.theme.highlight_text : hv_color(ctx, hv_classify(b)));
            }
        }
    }

    // ── Footer ────────────────────────────────────────────────────────────────
    // Hint markup (hint_markup.h).  Start saves only a modified, writable file.  In Edit and Goto the live
    // value (the byte, the address) is protected: it is cut last.  Confirm and Back are not shown (A writes
    // or jumps and B cancels: understood), D-pad steps are drawn as arrows
    char val[16] = "";
    HintSpec hs = { "", NULL, { 0, false, false }, false };
    if (hv.mode == HVM_READ) {
        hs.markup = tr(hv.modified && !hv.read_only ? "Hint_Hex_Modified" : "Hint_Hex_Read");
        hs.prot.protect_keys = hv.modified && !hv.read_only ? HINT_PROT_HEX_SAVE : HINT_PROT_HEX_READ;
    } else if (hv.mode == HVM_EDIT) {
        snprintf(val, sizeof(val), "%02X", (unsigned)(hv.edit_buf & 0xFF));
        hs.markup = tr("Hint_Hex_Edit");
        hs.value = val;
        hs.prot.protect_value = true;
    } else if (hv.mode == HVM_GOTO) {
        snprintf(val, sizeof(val), "%06X", (unsigned)(hv.goto_addr < 0 ? 0 : hv.goto_addr) & 0xFFFFFFu);
        hs.markup = tr("Hint_Hex_Goto");
        hs.value = val;
        hs.prot.protect_value = true;
    }
    ui_draw_footer_hints(ctx, &hs, ui_len(ctx, 8), ctx->render.view_w, ctx->render.view_h, 0);

    dialogs_editor_draw(ctx);
}
