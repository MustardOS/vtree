// keyboard.c — On-screen keyboard (OSK): key tables, logic, input and render
// ---------------------------------------------------------------------------
// The auto-repeat state and timing live in main.c; osk_handle_button() says
// which repeat to start.
// ---------------------------------------------------------------------------

#include "keyboard.h"
#include "dialogs.h"
#include "fileactions.h"
#include "fonts.h"
#include "kbd_labels.h"
#include "lang.h"
#include "osk_field.h"
#include "osk_layout.h"
#include "render.h"
#include "ui_audio.h"
#include "ui_draw.h"
#include "viewer.h"
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// OSK: keymaps (3 layers × 4 rows × 10 cols)
// All rows are exactly 10 wide — no variable-length complexity.
// Lower/Upper: numbers at top, QWERTY below, filename punctuation on bottom rows.
// Special: shifted-number symbols at top, brackets/math row 1, punctuation row 2,
//          numbers as fallback row 3 (avoids a Y-press to type e.g. "v2").
// ---------------------------------------------------------------------------
// OSK_COLS and OSK_CHAR_ROWS come from osk_layout.h.

// Most bytes the text can hold (osk.buf is 256, with the NUL and a spare byte)
#define OSK_MAX_LEN 254

static const char osk_keys[OSK_LAYER_COUNT][OSK_CHAR_ROWS][OSK_COLS] = {
    { // OSK_LOWER  (Y → OSK_UPPER)
        {'1','2','3','4','5','6','7','8','9','0'},
        {'q','w','e','r','t','y','u','i','o','p'},
        {'a','s','d','f','g','h','j','k','l','.'},
        {'z','x','c','v','b','n','m',',','-','_'},
    },
    { // OSK_UPPER  (Y → OSK_SPECIAL)
        {'1','2','3','4','5','6','7','8','9','0'},
        {'Q','W','E','R','T','Y','U','I','O','P'},
        {'A','S','D','F','G','H','J','K','L','.'},
        {'Z','X','C','V','B','N','M',',','-','_'},
    },
    { // OSK_SPECIAL  (Y → OSK_LOWER)
        {'!','@','#','$','%','^','&','*','(',')'},
        {'`','~','+','=','{','}','[',']','<','>'},
        {'|','\\',':',';','"','\'','?','/','-','_'},
        {'1','2','3','4','5','6','7','8','9','0'},
    },
};

static const char *osk_layer_labels[OSK_LAYER_COUNT] = { "OSK_Layer_Lower", "OSK_Layer_Upper", "OSK_Layer_Special" };

// Action row (below the key grid): TAB | SPACE (wide) | ENTER
#define OSK_ACT_TAB    0
#define OSK_ACT_SPACE  1
#define OSK_ACT_ENTER  2
static const char *osk_act_labels[OSK_ACT_COLS] = { "OSK_Tab", "OSK_Space", "OSK_Enter" };

// ---------------------------------------------------------------------------
// OSK — logic
// ---------------------------------------------------------------------------

// Counts keyboard sessions, for the render caches (see draw_osk).  Static,
// main thread only.
static unsigned osk_session;

// Common init shared by all entry points
static void osk_init_common(AppContext *ctx) {
    osk_session++;
    ctx->input.osk.row         = 0;
    ctx->input.osk.col         = 0;
    ctx->input.osk.layer       = OSK_UPPER;
    ctx->input.osk.insert_mode = true;   // start in INSERT mode
    ctx->input.osk.kb_visible  = true;   // keyboard shown by default
}

// Insert character at cursor position (insert or overwrite)
static void osk_type(AppContext *ctx, char ch) {
    if (ctx->input.osk.insert_mode) {
        if (ctx->input.osk.len >= OSK_MAX_LEN) return;
        memmove(&ctx->input.osk.buf[ctx->input.osk.cursor + 1], &ctx->input.osk.buf[ctx->input.osk.cursor], ctx->input.osk.len - ctx->input.osk.cursor + 1);
        ctx->input.osk.buf[ctx->input.osk.cursor] = ch;
        ctx->input.osk.len++;
        ctx->input.osk.cursor++;
    } else {
        if (ctx->input.osk.cursor < ctx->input.osk.len) {
            ctx->input.osk.buf[ctx->input.osk.cursor] = ch;
            ctx->input.osk.cursor++;
        } else if (ctx->input.osk.len < OSK_MAX_LEN) {
            ctx->input.osk.buf[ctx->input.osk.len] = ch;
            ctx->input.osk.len++;
            ctx->input.osk.buf[ctx->input.osk.len] = '\0';
            ctx->input.osk.cursor++;
        }
    }
}

// Backspace: delete character to the left of cursor
void osk_backspace(AppContext *ctx) {
    if (ctx->input.osk.cursor <= 0) return;
    memmove(&ctx->input.osk.buf[ctx->input.osk.cursor - 1], &ctx->input.osk.buf[ctx->input.osk.cursor], ctx->input.osk.len - ctx->input.osk.cursor + 1);
    ctx->input.osk.len--;
    ctx->input.osk.cursor--;
}

static void osk_cycle_layer(AppContext *ctx) {
    switch (ctx->input.osk.layer) {
        case OSK_UPPER:   ctx->input.osk.layer = OSK_LOWER;   break;
        case OSK_LOWER:   ctx->input.osk.layer = OSK_SPECIAL;  break;
        default:          ctx->input.osk.layer = OSK_UPPER;   break;
    }
}

// Move text cursor (caret) left/right within buffer
void osk_cursor_left(AppContext *ctx)  { if (ctx->input.osk.cursor > 0)       ctx->input.osk.cursor--; }
void osk_cursor_right(AppContext *ctx) { if (ctx->input.osk.cursor < ctx->input.osk.len)  ctx->input.osk.cursor++; }

// D-pad navigation within the keyboard grid
void osk_move(AppContext *ctx, int dr, int dc) {
    if (dr != 0) {
        int nr = (ctx->input.osk.row + dr + OSK_CHAR_ROWS + 1) % (OSK_CHAR_ROWS + 1);
        if (ctx->input.osk.row < OSK_CHAR_ROWS && nr == OSK_CHAR_ROWS)
            ctx->input.osk.col = (ctx->input.osk.col * OSK_ACT_COLS) / OSK_COLS;
        else if (ctx->input.osk.row == OSK_CHAR_ROWS && nr < OSK_CHAR_ROWS)
            ctx->input.osk.col = (ctx->input.osk.col * OSK_COLS) / OSK_ACT_COLS;
        ctx->input.osk.row = nr;
    }
    if (dc != 0) {
        int max = (ctx->input.osk.row == OSK_CHAR_ROWS) ? OSK_ACT_COLS : OSK_COLS;
        ctx->input.osk.col = (ctx->input.osk.col + dc + max) % max;
    }
}

// ---------------------------------------------------------------------------
// OSK confirm — commit based on purpose (defined before osk_press)
// ---------------------------------------------------------------------------
// Say why a typed name was not used; the message box shows over the explorer.
static void report_name(AppContext *ctx, FileactionsName result) {
    const char *key = NULL;
    switch (result) {
    case FILEACTIONS_NAME_OK:      return;
    case FILEACTIONS_NAME_INVALID: key = "Error_NameInvalid"; break;
    case FILEACTIONS_NAME_EXISTS:  key = "Error_NameExists";  break;
    case FILEACTIONS_NAME_FAILED:  key = "Error_NameFailed";  break;
    }
    dialogs_message_open(ctx, tr("Error_NameTitle"), tr(key));
}

static void osk_confirm(AppContext *ctx) {
    if (ctx->input.osk_purpose == OSK_FOR_RENAME) {
        report_name(ctx, fileactions_rename(ctx, ctx->input.osk.dir_path, ctx->input.osk.orig_name, ctx->input.osk.buf));
        ctx->explorer.current_mode = MODE_EXPLORER;
    } else if (ctx->input.osk_purpose == OSK_FOR_NEW_FILE) {
        report_name(ctx, fileactions_new_file(ctx, ctx->input.osk.dir_path, ctx->input.osk.buf));
        ctx->explorer.current_mode = MODE_EXPLORER;
    } else if (ctx->input.osk_purpose == OSK_FOR_NEW_DIR) {
        report_name(ctx, fileactions_new_dir(ctx, ctx->input.osk.dir_path, ctx->input.osk.buf));
        ctx->explorer.current_mode = MODE_EXPLORER;
    } else if (ctx->input.osk_purpose == OSK_FOR_SETTINGS_PATH) {
        // Written back only if the text was changed (the target may be a longer path
        // than the field holds, which an unchanged Confirm must not truncate)
        if (ctx->input.osk_path_target && ctx->input.osk.len > 0 &&
            strcmp(ctx->input.osk.buf, ctx->input.osk.orig_name) != 0)
            strncpy(ctx->input.osk_path_target, ctx->input.osk.buf, MAX_PATH - 1);
        ctx->input.osk_path_target = NULL;
        ctx->explorer.current_mode    = MODE_SETTINGS;
    } else if (ctx->input.osk_purpose == OSK_FOR_TV_SEARCH) {
        viewer_search_commit(ctx, ctx->input.osk.buf);  // sets current_mode = MODE_VIEW_TEXT
    } else { // OSK_FOR_TEXT_EDIT
        viewer_osk_commit(ctx, ctx->input.osk.buf);
    }
    ctx->input.osk_purpose = OSK_FOR_RENAME;
}

// A-button / action-row press
static void osk_press(AppContext *ctx) {
    if (ctx->input.osk.row < OSK_CHAR_ROWS) {
        osk_type(ctx, osk_keys[ctx->input.osk.layer][ctx->input.osk.row][ctx->input.osk.col]);
    } else {
        switch (ctx->input.osk.col) {
            case OSK_ACT_TAB:   osk_type(ctx, '\t'); break;
            case OSK_ACT_SPACE: osk_type(ctx, ' ');  break;
            case OSK_ACT_ENTER: osk_confirm(ctx);  break;
        }
    }
}

// ---------------------------------------------------------------------------
// OSK — input
// ---------------------------------------------------------------------------

// Leave the OSK for wherever its purpose came from.
static void osk_cancel(AppContext *ctx) {
    if (ctx->input.osk_purpose == OSK_FOR_TEXT_EDIT) {
        viewer_osk_cancel(ctx);
    } else if (ctx->input.osk_purpose == OSK_FOR_TV_SEARCH) {
        ctx->explorer.current_mode = MODE_VIEW_TEXT;
    } else if (ctx->input.osk_purpose == OSK_FOR_SETTINGS_PATH) {
        ctx->input.osk_path_target = NULL;
        ctx->explorer.current_mode = MODE_SETTINGS;
    } else {
        ctx->explorer.current_mode = MODE_EXPLORER;
    }
    ctx->input.osk_purpose = OSK_FOR_RENAME;
}

// L1 / R1  → caret left / right (always, with their own held flags).
// D-pad    → grid navigation when kb_visible; caret when hidden.
// All face/menu buttons use cfg.osk_k_* (fully rebindable).
OskResult osk_handle_button(AppContext *ctx, SDL_GameControllerButton btn) {
    if (btn == ctx->config.cfg.osk_k_cancel) {
        osk_cancel(ctx);
    } else if (btn == ctx->config.cfg.osk_k_type && !ctx->input.osk.kb_visible) {
        ui_sound_osk_type(ctx);
        osk_confirm(ctx);
    } else if (btn == ctx->config.cfg.osk_k_shift) {
        osk_cycle_layer(ctx);
    } else if (btn == ctx->config.cfg.osk_k_ins) {
        ctx->input.osk.insert_mode = !ctx->input.osk.insert_mode;
    } else if (btn == ctx->config.cfg.osk_k_toggle) {
        ctx->input.osk.kb_visible = !ctx->input.osk.kb_visible;
    } else if (btn == ctx->config.cfg.osk_k_type) {
        ui_sound_osk_type(ctx);
        osk_press(ctx);
    } else if (btn == ctx->config.cfg.osk_k_bksp) {
        ui_sound_osk_bksp(ctx);
        osk_backspace(ctx);
        return OSK_HOLD_BKSP;
    } else if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
        osk_cursor_left(ctx);
        return OSK_HOLD_CARET_LEFT;
    } else if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
        osk_cursor_right(ctx);
        return OSK_HOLD_CARET_RIGHT;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
        if (ctx->input.osk.kb_visible) { osk_move(ctx, -1, 0); return OSK_HOLD_UP; }
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
        if (ctx->input.osk.kb_visible) { osk_move(ctx, +1, 0); return OSK_HOLD_DOWN; }
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
        if (ctx->input.osk.kb_visible) osk_move(ctx, 0, -1);
        else                           osk_cursor_left(ctx);
        return OSK_HOLD_LEFT;
    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
        if (ctx->input.osk.kb_visible) osk_move(ctx, 0, +1);
        else                           osk_cursor_right(ctx);
        return OSK_HOLD_RIGHT;
    }
    return OSK_DONE;
}

// ---------------------------------------------------------------------------
// OSK entry points
// ---------------------------------------------------------------------------

void osk_enter(AppContext *ctx, const char *dir, const char *filename) {
    memset(&ctx->input.osk, 0, sizeof(ctx->input.osk));
    strncpy(ctx->input.osk.dir_path,  dir,      MAX_PATH - 1); ctx->input.osk.dir_path[MAX_PATH - 1] = '\0';
    strncpy(ctx->input.osk.orig_name, filename, 255);           ctx->input.osk.orig_name[255] = '\0';
    strncpy(ctx->input.osk.buf,       filename, 255);           ctx->input.osk.buf[255] = '\0';
    ctx->input.osk.len    = (int)strlen(ctx->input.osk.buf);
    ctx->input.osk.cursor = ctx->input.osk.len;
    osk_init_common(ctx);
    ctx->explorer.current_mode = MODE_OSK;
}

// Entry point for settings path editing
void osk_enter_path(AppContext *ctx, char *target, const char *current_val) {
    memset(&ctx->input.osk, 0, sizeof(ctx->input.osk));
    strncpy(ctx->input.osk.buf,       current_val, 255); ctx->input.osk.buf[255] = '\0';
    strncpy(ctx->input.osk.orig_name, current_val, 255); ctx->input.osk.orig_name[255] = '\0';
    ctx->input.osk.len         = (int)strlen(ctx->input.osk.buf);
    ctx->input.osk.cursor      = ctx->input.osk.len;
    ctx->input.osk_path_target = target;
    osk_init_common(ctx);
    ctx->input.osk_purpose  = OSK_FOR_SETTINGS_PATH;
    ctx->explorer.current_mode = MODE_OSK;
}

// Entry point for text-editor line editing
void osk_enter_tv(AppContext *ctx, const char *line_text) {
    memset(&ctx->input.osk, 0, sizeof(ctx->input.osk));
    strncpy(ctx->input.osk.buf,       line_text, 255); ctx->input.osk.buf[255] = '\0';
    strncpy(ctx->input.osk.orig_name, line_text, 255); ctx->input.osk.orig_name[255] = '\0';
    ctx->input.osk.len    = (int)strlen(ctx->input.osk.buf);
    ctx->input.osk.cursor = ctx->input.osk.len;
    osk_init_common(ctx);
    ctx->input.osk_purpose  = OSK_FOR_TEXT_EDIT;
    ctx->explorer.current_mode = MODE_OSK;
}

// Entry point for viewer search input (pre-filled with last query)
void osk_enter_search(AppContext *ctx, const char *query) {
    memset(&ctx->input.osk, 0, sizeof(ctx->input.osk));
    strncpy(ctx->input.osk.buf,       query, 255); ctx->input.osk.buf[255] = '\0';
    strncpy(ctx->input.osk.orig_name, query, 255); ctx->input.osk.orig_name[255] = '\0';
    ctx->input.osk.len    = (int)strlen(ctx->input.osk.buf);
    ctx->input.osk.cursor = ctx->input.osk.len;
    osk_init_common(ctx);
    ctx->input.osk_purpose  = OSK_FOR_TV_SEARCH;
    ctx->explorer.current_mode = MODE_OSK;
}

// Entry point for creating a new file or directory
void osk_enter_new(AppContext *ctx, const char *dir, bool is_dir) {
    memset(&ctx->input.osk, 0, sizeof(ctx->input.osk));
    strncpy(ctx->input.osk.dir_path, dir, MAX_PATH - 1); ctx->input.osk.dir_path[MAX_PATH - 1] = '\0';
    ctx->input.osk.buf[0]    = '\0';
    ctx->input.osk.len       = 0;
    ctx->input.osk.cursor    = 0;
    osk_init_common(ctx);
    ctx->input.osk_purpose  = is_dir ? OSK_FOR_NEW_DIR : OSK_FOR_NEW_FILE;
    ctx->explorer.current_mode = MODE_OSK;
}

// ---------------------------------------------------------------------------
// btn_label() lives in kbd_labels.c (with the --keyb lookup), so it can be tested on its own.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// OSK — render
// ---------------------------------------------------------------------------
// The input field shows tabs as spaces up to the next tab stop; the buffer
// itself is never changed.  The measuring is in osk_field.c.
#define OSK_TEXT_LEN 256    // size of osk.buf, including the NUL
typedef char osk_text_len_matches_buf[(OSK_TEXT_LEN == sizeof(((OSKState *)0)->buf)) ? 1 : -1];

// Derived render data, kept between frames so that a frame does no measuring
// and no recomputing of what has not changed.  Static and main-thread only
// (draw_osk is the only user); each cache holds the key it was made for and is
// rebuilt when the key differs.  None of it owns memory.
static struct {                       // layout: screen size, footer, keys shown
    bool        valid;
    int         w, h, footer_h;
    OskLayout   l;
} layout_cache;

static struct {                       // palette: theme bytes and insert mode
    bool        valid;
    Theme       theme;
    bool        insert;
    OskPalette  p;
} palette_cache;

// Text widths: fonts, OSK session, key size.  Strings and fonts only change
// between sessions (language, font and rotation changes need Settings, which
// closes the OSK).
static struct {
    bool        valid;
    TTF_Font   *f_field, *f_title;    // keys only, never dereferenced here
    unsigned    gen, session;
    int         kw;
    int         act[OSK_ACT_COLS];   // TAB, SPACE, ENTER in the field font
    int         layer[OSK_LAYER_COUNT];   // tab texts, title font
    int         state[2];             // badge text: [0] OVR, [1] INS, title font
    int         title_w;              // the title for this session's purpose
    int         reserve_w;            // widest count text ("254/254"), title font
} width_cache;

// The text field's derived data: where the caret is, how wide the character
// under it is, where each run of text between tabs starts, and the count text.
// Rebuilt only when the buffer, the caret, the fonts or the session change, so
// a frame in which nothing changed measures nothing.  Keyed on a copy of the
// buffer.  The measuring itself is osk_field_measure().  Up to 128 tab runs
// are kept: the entry points can load up to 255 bytes, which alternate tab and
// letter give 128 runs.
static struct {
    bool            valid;
    TTF_Font       *f_field, *f_title;    // keys only, never dereferenced here
    unsigned        gen, session;
    int             field_px;
    char            buf[OSK_TEXT_LEN];
    int             len, cursor;          // as given (the metrics hold the snapped cursor)
    OskFieldMetrics m;
    char            count[16];            // "len/OSK_MAX_LEN"
    int             count_w;
} field_cache;

static int text_w(TTF_Font *f, const char *s) {
    int w = 0;
    if (f && TTF_SizeUTF8(f, s, &w, NULL) != 0) w = 0;   // unmeasurable: 0, still drawn
    return w;
}

// OskMeasureFn over a TTF font: the n bytes are copied to a terminated string
// (SDL_ttf needs one), measured as UTF-8, as drawing renders UTF-8
static int measure_utf8(void *user, const char *s, int n) {
    char tmp[OSK_TEXT_LEN + 1];
    if (n <= 0 || n > OSK_TEXT_LEN) return 0;
    memcpy(tmp, s, (size_t)n);
    tmp[n] = '\0';
    return text_w((TTF_Font *)user, tmp);
}

// Refresh field_cache if anything it depends on changed.  Measures with
// TTF_SizeUTF8, as drawing renders UTF-8.  The cursor stays a byte offset (a
// known issue with multi-byte characters).
static void field_cache_update(const OSKState *osk, TTF_Font *f_field, TTF_Font *f_title, int field_px) {
    int len = SDL_clamp(osk->len, 0, OSK_TEXT_LEN - 1);
    int cursor = SDL_clamp(osk->cursor, 0, len);
    unsigned gen = fonts_osk_generation();
    if (field_cache.valid && field_cache.f_field == f_field && field_cache.f_title == f_title &&
        field_cache.gen == gen && field_cache.session == osk_session && field_cache.field_px == field_px &&
        field_cache.len == len && field_cache.cursor == cursor &&
        memcmp(field_cache.buf, osk->buf, (size_t)len + 1) == 0)
        return;

    field_cache.f_field = f_field; field_cache.f_title = f_title;
    field_cache.gen = gen; field_cache.session = osk_session; field_cache.field_px = field_px;
    memcpy(field_cache.buf, osk->buf, (size_t)len);
    field_cache.buf[len] = '\0';
    field_cache.len = len; field_cache.cursor = cursor;

    // A NULL font measures as 0 everywhere; the text is then drawn at x 0
    osk_field_measure(field_cache.buf, len, cursor, field_px / 2 + 2, measure_utf8, f_field, &field_cache.m);

    snprintf(field_cache.count, sizeof(field_cache.count), "%d/%d", len, OSK_MAX_LEN);
    field_cache.count_w = text_w(f_title, field_cache.count);
    field_cache.valid = true;
}

static int text_h(TTF_Font *f) {
    return f ? TTF_FontHeight(f) : 0;
}

// Draw text centred in box (horizontally by its measured width w)
static void draw_label_centred(TTF_Font *f, const char *s, int w, const SDL_Rect *box, SDL_Color col) {
    draw_txt(f, s, box->x + (box->w - w) / 2, box->y + (box->h - text_h(f)) / 2, col);
}

// The same, but a label wider than its rect (a squeezed title row) is clipped
// to the rect so it cannot spill over its neighbours; the clip goes back to
// restore afterwards.
static void draw_label_in(SDL_Renderer *rend, const SDL_Rect *restore, TTF_Font *f, const char *s, int w,
                          const SDL_Rect *box, SDL_Color col) {
    if (w <= box->w) { draw_label_centred(f, s, w, box, col); return; }
    SDL_RenderSetClipRect(rend, box);
    draw_label_centred(f, s, w, box, col);
    SDL_RenderSetClipRect(rend, restore);
}

// The layout for the current screen, footer and keys shown, from the cache.
// The "too small" message is logged once per screen size and footer height.
static const OskLayout *osk_current_layout(AppContext *ctx) {
    static int logged_w = -1, logged_h = -1, logged_footer = -1;
    const bool keys = ctx->input.osk.kb_visible;
    int footer_h = ui_footer_bar_h(ctx);
    if (!layout_cache.valid || layout_cache.w != ctx->render.view_w || layout_cache.h != ctx->render.view_h ||
        layout_cache.footer_h != footer_h || layout_cache.l.keys_shown != keys) {
        osk_layout_compute(ctx->render.view_w, ctx->render.view_h, footer_h, keys, &layout_cache.l);
        layout_cache.w = ctx->render.view_w; layout_cache.h = ctx->render.view_h; layout_cache.footer_h = footer_h;
        layout_cache.valid = true;
        if (!layout_cache.l.fits && (logged_w != ctx->render.view_w || logged_h != ctx->render.view_h ||
                                     logged_footer != footer_h)) {
            logged_w = ctx->render.view_w; logged_h = ctx->render.view_h; logged_footer = footer_h;
            vtree_log("OSK: %dx%d is too small for the keyboard, drawing it clipped\n",
                      ctx->render.view_w, ctx->render.view_h);
        }
    }
    return &layout_cache.l;
}

// The title text for what the keyboard is being used for
static const char *osk_title_text(const AppContext *ctx) {
    switch (ctx->input.osk_purpose) {
    case OSK_FOR_RENAME:        return tr("OSK_Title_Rename");
    case OSK_FOR_NEW_FILE:      return tr("OSK_Title_NewFile");
    case OSK_FOR_NEW_DIR:       return tr("OSK_Title_NewFolder");
    case OSK_FOR_SETTINGS_PATH: return tr("OSK_Title_Settings");
    case OSK_FOR_TV_SEARCH:     return tr("OSK_Title_Search");
    default:                    return tr("OSK_Title_EditLine");
    }
}

// Open or resize the keyboard's fonts for the coming frame.  The main loop
// calls this before anything is drawn: changing the fonts drops the text cache
// and the character textures, which must not happen between queued draws.
void osk_prepare(AppContext *ctx) {
    const OskLayout *L = osk_current_layout(ctx);
    const int px[OSK_FONT_COUNT] = {
        [OSK_FONT_KEY] = L->key_px, [OSK_FONT_KEY_SEL] = L->key_sel_px,
        [OSK_FONT_FIELD] = L->field_px, [OSK_FONT_TITLE] = L->title_px
    };
    fonts_osk_ensure(ctx, px);
}

void draw_osk(AppContext *ctx) {
    SDL_Renderer *rend = ctx->render.renderer;
    const AppConfig *cfg = &ctx->config.cfg;
    const OSKState *osk = &ctx->input.osk;
    const bool keys = osk->kb_visible;

    // ── Layout and palette (cached) ──────────────────────────────────────────
    const OskLayout *L = osk_current_layout(ctx);

    if (!palette_cache.valid || palette_cache.insert != osk->insert_mode ||
        memcmp(&palette_cache.theme, &cfg->theme, sizeof(Theme)) != 0) {
        osk_palette(&cfg->theme, osk->insert_mode, &palette_cache.p);
        palette_cache.theme = cfg->theme;
        palette_cache.insert = osk->insert_mode;
        palette_cache.valid = true;
    }
    const OskPalette *P = &palette_cache.p;

    // ── Fonts: whatever osk_prepare() left open, or today's fixed ones if the
    // keyboard's would not open (or no prepare ran).  Nothing is opened or
    // closed here, so no texture is dropped in mid-frame.
    bool own = true;
    for (int i = 0; i < OSK_FONT_COUNT; i++)
        if (!ctx->render.font_osk[i]) own = false;
    TTF_Font *f_key   = own ? ctx->render.font_osk[OSK_FONT_KEY]     : ctx->render.font_menu;
    TTF_Font *f_sel   = own ? ctx->render.font_osk[OSK_FONT_KEY_SEL] : ctx->render.font_menu;
    TTF_Font *f_field = own ? ctx->render.font_osk[OSK_FONT_FIELD]   : ctx->render.font_list;
    TTF_Font *f_title = own ? ctx->render.font_osk[OSK_FONT_TITLE]   : ctx->render.font_header;

    // ── Text widths (cached) ─────────────────────────────────────────────────
    if (!width_cache.valid || width_cache.gen != fonts_osk_generation() ||
        width_cache.f_field != f_field || width_cache.f_title != f_title ||
        width_cache.session != osk_session || width_cache.kw != L->kw) {
        width_cache.f_field = f_field;
        width_cache.f_title = f_title;
        for (int i = 0; i < OSK_ACT_COLS; i++) width_cache.act[i] = text_w(f_field, tr(osk_act_labels[i]));
        for (int i = 0; i < OSK_LAYER_COUNT; i++) width_cache.layer[i] = text_w(f_title, tr(osk_layer_labels[i]));
        width_cache.state[0] = text_w(f_title, tr("OSK_StateOvr"));
        width_cache.state[1] = text_w(f_title, tr("OSK_StateIns"));
        width_cache.title_w = text_w(f_title, osk_title_text(ctx));
        char widest[16];
        snprintf(widest, sizeof(widest), "%d/%d", OSK_MAX_LEN, OSK_MAX_LEN);
        width_cache.reserve_w = text_w(f_title, widest);
        width_cache.gen = fonts_osk_generation();
        width_cache.session = osk_session;
        width_cache.kw = L->kw;
        width_cache.valid = true;
    }

    // ── Darkening backdrop, then the box ─────────────────────────────────────
    SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(rend, 0, 0, 0, 160);
    SDL_Rect scr = {0, 0, ctx->render.view_w, ctx->render.view_h};
    SDL_RenderFillRect(rend, &scr);
    ui_fill_round_rect(ctx, &L->box, L->box_radius, P->box_fill);
    SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_NONE);
    ui_stroke_round_rect(ctx, &L->box, L->box_radius, OSK_BOX_BORDER, P->box_edge);
    SDL_RenderSetClipRect(rend, &L->box);

    // ── Title row ────────────────────────────────────────────────────────────
    // Title on the left; on the right the layer tabs (the current one outlined)
    // and the INS/OVR badge.  osk_title_fit decides what fits.
    {
        const int ins = osk->insert_mode ? 1 : 0;
        OskTitleFit fit;
        osk_title_fit(&L->title_row, L->title_h, width_cache.title_w, width_cache.layer,
                      width_cache.state[ins], (int)osk->layer, &fit);
        int ty = L->title_row.y + (L->title_row.h - text_h(f_title)) / 2;

        if (fit.title.w > 0) {
            const char *title_lbl = osk_title_text(ctx);
            if (fit.title_clipped)     // ellipsised; measures, but only while it does not fit
                draw_txt_clipped(f_title, title_lbl, fit.title.x, ty, fit.title.w, P->dim_text);
            else
                draw_txt(f_title, title_lbl, fit.title.x, ty, P->dim_text);
        }

        if (P->badge_filled)       // overwrite: filled; insert: quiet outline
            ui_fill_round_rect(ctx, &fit.badge, L->tab_radius, P->badge_fill);
        else
            ui_stroke_round_rect(ctx, &fit.badge, L->tab_radius, L->tab_border, P->badge_outline);
        draw_label_in(rend, &L->box, f_title, ins ? tr("OSK_StateIns") : tr("OSK_StateOvr"),
                      width_cache.state[ins], &fit.badge, P->badge_label);

        for (int i = 0; i < OSK_LAYER_COUNT; i++) {
            if (!fit.tab_shown[i]) continue;
            bool cur = i == (int)osk->layer;
            if (cur) ui_stroke_round_rect(ctx, &fit.tab[i], L->tab_radius, L->tab_border, P->tab_outline);
            draw_label_in(rend, &L->box, f_title, tr(osk_layer_labels[i]), width_cache.layer[i], &fit.tab[i],
                          cur ? P->label : P->dim_text);
        }
    }

    // ── Input field ──────────────────────────────────────────────────────────
    const SDL_Rect *field = &L->field;
    SDL_SetRenderDrawColor(rend, P->field_fill.r, P->field_fill.g, P->field_fill.b, 255);
    SDL_RenderFillRect(rend, field);
    {
        SDL_Color edge = P->field_edge;
        edge.a = 255;
        ui_draw_border(ctx, field, ui_len(ctx, 1), edge);
    }

    if (f_field) {
        field_cache_update(osk, f_field, f_title, L->field_px);
        const int inset = field->h / 5;
        const int text_left = field->x + inset;
        const int text_top  = field->y + (field->h - text_h(f_field)) / 2;

        // The count (len/OSK_MAX_LEN) on the right, if its reserve takes at most a
        // third of the field; the text then stops short of it
        const bool show_count = f_title && osk_field_count_fits(width_cache.reserve_w, inset, field->w);
        const int reserve = show_count ? osk_field_count_reserve(width_cache.reserve_w, inset) : 0;
        const int inner_w = field->w - 2 - reserve;
        SDL_Rect clip_r = {field->x + 1, field->y + 1, inner_w, field->h - 2};

        // Keep the caret visible: scroll right if it is within margin of the right
        // edge, left if it is before the start
        const OskFieldMetrics *fm = &field_cache.m;
        const int margin = osk_field_margin(L->field_px, osk->insert_mode, fm->char_w, L->caret_thick);
        const int caret_raw = fm->caret_raw;
        ctx->input.osk.scroll_x = osk_field_scroll(osk->scroll_x, caret_raw, inner_w, inset, margin);

        SDL_RenderSetClipRect(rend, &clip_r);
        const int draw_x = text_left - ctx->input.osk.scroll_x;
        if (fm->tabbed) {
            for (int k = 0; k < fm->nruns; k++) {
                const OskRun *r = &fm->runs[k];
                int rx = draw_x + r->x;
                if (rx + r->w < clip_r.x || rx > clip_r.x + clip_r.w) continue;   // not in view
                char run[OSK_TEXT_LEN];
                memcpy(run, field_cache.buf + r->start, (size_t)r->len);
                run[r->len] = '\0';
                draw_txt(f_field, run, rx, text_top, P->field_text);
            }
        } else if (field_cache.len > 0) {
            draw_txt(f_field, field_cache.buf, draw_x, text_top, P->field_text);
        }

        // Caret: blinking bar (insert) or underline as wide as the character under
        // it (overwrite)
        // (timed, not counted in frames: an idle screen draws few of them)
        if ((SDL_GetTicks() / 500) % 2 == 0) {
            const int vpad = SDL_max(2, field->h / 8);
            const int caret_px = draw_x + caret_raw;
            SDL_SetRenderDrawColor(rend, P->field_text.r, P->field_text.g, P->field_text.b, 255);
            SDL_Rect cur;
            if (osk->insert_mode) {
                cur.x = caret_px; cur.y = field->y + vpad; cur.w = L->caret_thick; cur.h = field->h - 2 * vpad;
            } else {
                cur.x = caret_px; cur.y = field->y + field->h - vpad - L->caret_thick;
                cur.w = fm->char_w; cur.h = L->caret_thick;
            }
            SDL_RenderFillRect(rend, &cur);
        }

        if (show_count) {
            SDL_Rect whole = {field->x + 1, field->y + 1, field->w - 2, field->h - 2};
            SDL_RenderSetClipRect(rend, &whole);
            draw_txt(f_title, field_cache.count, field->x + field->w - inset - field_cache.count_w,
                     field->y + (field->h - text_h(f_title)) / 2, P->dim_text);
        }
        SDL_RenderSetClipRect(rend, &L->box);
    }

    // ── Keyboard section (only when visible) ─────────────────────────────────
    if (keys) {
        const bool sel_char = osk->row < OSK_CHAR_ROWS;

        // Caps and labels; the selected key is drawn last, over its neighbours
        for (int r = 0; r < OSK_CHAR_ROWS; r++) {
            for (int c = 0; c < OSK_COLS; c++) {
                if (osk->row == r && osk->col == c) continue;
                char ch = osk_keys[osk->layer][r][c];
                if (!ch) continue;
                SDL_Rect cap = osk_layout_cap(L, r, c);
                ui_fill_round_rect(ctx, &cap, osk_layout_cap_radius(&cap), P->cap);
                // The digits are dimmed wherever they are (top row, or bottom row in !@#)
                draw_char_centred(f_key, ch, &cap, (ch >= '0' && ch <= '9') ? P->dim_label : P->label);
            }
        }

        // Action row: TAB | SPACE (dimmer cap and label) | ENTER
        for (int c = 0; c < OSK_ACT_COLS; c++) {
            if (osk->row == OSK_CHAR_ROWS && osk->col == c) continue;
            SDL_Rect cap = osk_layout_cap(L, OSK_CHAR_ROWS, c);
            bool space = c == OSK_ACT_SPACE;
            ui_fill_round_rect(ctx, &cap, osk_layout_cap_radius(&cap), space ? P->cap_space : P->cap);
            draw_label_centred(f_field, tr(osk_act_labels[c]), width_cache.act[c], &cap,
                               space ? P->dim_label : P->label);
        }

        // Selected key: grown, highlighted, outlined
        SDL_Rect cap = osk_layout_cap(L, osk->row, osk->col);
        SDL_Rect sel = osk_layout_sel(L, osk->row, osk->col);
        int sel_r = osk_layout_cap_radius(&cap) + OSK_SEL_RADIUS_ADD;
        ui_fill_round_rect(ctx, &sel, sel_r, P->sel_fill);
        ui_stroke_round_rect(ctx, &sel, sel_r, L->pop, P->sel_outline);
        if (sel_char)
            draw_char_centred(f_sel, osk_keys[osk->layer][osk->row][osk->col], &sel, P->sel_label);
        else
            draw_label_centred(f_field, tr(osk_act_labels[osk->col]), width_cache.act[osk->col],
                               &sel, P->sel_label);
    }
    SDL_RenderSetClipRect(rend, NULL);

    // ── Global footer — overwrite with OSK hint ───────────────────────────────
    // Hint markup (hint_markup.h): the tokens are the configured OSK buttons the handler reads (osk_handle_button),
    // and L1/R1 for the caret, which that handler reads as fixed buttons.  The Hide/Show button is always kept;
    // [A] OK (the type button) is shown only while the keys are hidden, the only time it confirms
    const bool grid_shown = ctx->input.osk.kb_visible;
    const HintSpec hs = { tr(grid_shown ? "Hint_Osk_Keys" : "Hint_Osk_Hidden"), NULL,
                          { grid_shown ? HINT_PROT_OSK_KEYS : HINT_PROT_OSK_HIDDEN, false, false }, false };
    ui_draw_footer_hints(ctx, &hs, ui_len(ctx, 12), ctx->render.view_w, ctx->render.view_h, 0);
}
