// flat_layout.c — geometry of the Flat modal boxes, the toast and the progress bar
// (pure computation; see flat_layout.h)
#include "flat_layout.h"

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void flat_metrics(const UiScale *ui, int fh_header, int fh_menu, int fh_footer, FlatMetrics *o) {
    if (fh_header <= 0) fh_header = ui->font_px[UI_FONT_HEADER];
    if (fh_menu   <= 0) fh_menu   = ui->font_px[UI_FONT_MENU];
    if (fh_footer <= 0) fh_footer = ui->font_px[UI_FONT_FOOTER];
    o->stripe   = ui_scale_len(ui, 3);
    o->edge     = ui_scale_len(ui, 1);
    o->pad_x    = ui_scale_len(ui, 16);
    o->pad_y    = ui_scale_len(ui, 8);
    o->title_h  = fh_header + ui_scale_len(ui, 12);
    o->icon     = ui_scale_len(ui, 32);
    o->icon_gap = ui_scale_len(ui, 10);
    o->row_pitch = fh_menu + ui_scale_len(ui, 10);
    o->row_pitch_icon = imax(o->row_pitch, o->icon + ui_scale_len(ui, 8));
    o->line_h   = fh_menu + ui_scale_len(ui, 6);
    o->hint_h   = fh_footer + ui_scale_len(ui, 10);
    o->bar_w    = ui_scale_len(ui, 3);
    o->chevron  = ui_scale_len(ui, 10);
    o->margin   = ui_scale_len(ui, 16);
    o->vmargin  = ui_scale_len(ui, 8);
    o->toast_h  = ui->font_px[UI_FONT_MENU] + ui_scale_len(ui, 16);
    o->toast_pad = ui_scale_len(ui, 12);
    o->toast_gap = ui_scale_len(ui, 8);
}

// A rect with every part clamped to the non-negative range
static SDL_Rect rect(int x, int y, int w, int h) {
    SDL_Rect r = { x, y, imax(0, w), imax(0, h) };
    return r;
}

// The height of the modal for the given parts (64-bit: the counts are clamped, not small)
static long long need_h(int stripe, int edge, int title, int hint, int body_lines, int line_h, int pad_y,
                        int shown, int pitch) {
    long long h = (long long)stripe + edge + title + hint;
    if (body_lines > 0) h += (long long)body_lines * line_h + 2LL * pad_y;
    h += (long long)shown * pitch;
    return h;
}

void flat_modal_layout(const FlatMetrics *m, const FlatModalSpec *s, FlatModal *o) {
    const int W = clampi(s->view_w, 0, FLAT_DIM_MAX), H = clampi(s->view_h, 0, FLAT_DIM_MAX);
    const int foot = clampi(s->foot_h, 0, H);
    const int area_h = H - foot;
    const int vm = imin(clampi(m->vmargin, 0, FLAT_DIM_MAX), area_h / 4);
    const int max_h = imax(0, area_h - 2 * vm);

    const int margin = imin(clampi(m->margin, 0, FLAT_DIM_MAX), W / 4);
    const int max_w = imax(1, W - 2 * margin);
    const int content = clampi(imax(s->content_w, s->has_hint ? s->hint_w : 0), 0, FLAT_DIM_MAX);
    const int pad_x = clampi(m->pad_x, 0, FLAT_DIM_MAX);
    // (room for the content between the paddings and the two border lines)
    int w = imax(clampi(s->min_w, 0, FLAT_DIM_MAX), content + 2 * pad_x + 2 * clampi(m->edge, 0, FLAT_DIM_MAX));
    w = imin(imin(clampi(w, 1, FLAT_DIM_MAX), max_w), W);

    const int stripe_h = clampi(m->stripe, 0, FLAT_DIM_MAX);
    const int edge = imin(clampi(m->edge, 0, FLAT_DIM_MAX), w / 2);
    const int pitch = imax(1, clampi(s->has_icons ? m->row_pitch_icon : m->row_pitch, 0, FLAT_DIM_MAX));
    const int line_h = imax(1, clampi(m->line_h, 0, FLAT_DIM_MAX));
    const int pad_y = clampi(m->pad_y, 0, FLAT_DIM_MAX);
    const int total_rows = clampi(s->rows, 0, FLAT_DIM_MAX);
    const int sel = total_rows > 0 ? clampi(s->sel, 0, total_rows - 1) : 0;

    int title = s->has_title ? clampi(s->title_h > 0 ? s->title_h : m->title_h, 0, FLAT_DIM_MAX) : 0;
    int hint  = s->has_hint  ? clampi(m->hint_h, 0, FLAT_DIM_MAX) : 0;
    int lines = clampi(s->body_lines, 0, FLAT_DIM_MAX);
    int shown = total_rows;

    // Too tall: window the rows (at least one stays), then shorten the body (at least a
    // line), then drop the hint, then the title.  Anything still too tall is cut at the
    // bottom when the parts are placed.
    if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h && shown > 0) {
        const long long room = (long long)max_h - need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, 0, pitch);
        shown = (int)(room > 0 ? (room / pitch < total_rows ? room / pitch : total_rows) : 0);
        if (shown < 1) shown = 1;
    }
    if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h && lines > 0) {
        const long long room = (long long)max_h - need_h(stripe_h, edge, title, hint, 0, line_h, pad_y, shown, pitch) - 2LL * pad_y;
        lines = (int)(room > 0 ? (room / line_h < lines ? room / line_h : lines) : 0);
        if (lines < 1) lines = 1;
    }
    if (s->protect_hint && hint > 0) {
        // A confirmation: the hint stays.  The title goes first, then the rows and the body lines
        // down to none (the box is then the stripe, the border and the hint)
        if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h) title = 0;
        if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h && shown > 0) {
            const long long room = (long long)max_h - need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, 0, pitch);
            shown = (int)(room > 0 ? (room / pitch < shown ? room / pitch : shown) : 0);
        }
        if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h && lines > 0) {
            const long long room = (long long)max_h - need_h(stripe_h, edge, title, hint, 0, line_h, pad_y, shown, pitch) - 2LL * pad_y;
            lines = (int)(room > 0 ? (room / line_h < lines ? room / line_h : lines) : 0);
        }
    } else {
        if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h) hint = 0;
        if (need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch) > max_h) title = 0;
    }

    long long want = need_h(stripe_h, edge, title, hint, lines, line_h, pad_y, shown, pitch);
    const int box_h = (int)(want < max_h ? want : max_h);

    o->box = rect((W - w) / 2, (area_h - box_h) / 2, w, box_h);
    const int bx = o->box.x, by = o->box.y;
    const int limit = by + box_h - imin(edge, box_h);       // the bottom of the usable space (inside the border)

    int cursor = by;
    // Each part takes what it wants of what is left
#define TAKE(want_h, var) do { int h_ = imin(imax(0, (want_h)), imax(0, limit - cursor)); var = h_; cursor += h_; } while (0)
    int stripe_got = 0, title_got = 0, pad_top = 0, lines_h = 0, rows_h = 0, hint_got = 0;
    TAKE(stripe_h, stripe_got);
    o->stripe = rect(bx, by, w, stripe_got);
    TAKE(title, title_got);
    const int px = imin(pad_x, (w - 2 * edge) / 2);
    o->text_x = bx + edge + px;
    o->text_w = imax(0, w - 2 * edge - 2 * px);
    o->title = rect(o->text_x, cursor - title_got, o->text_w, title_got);

    o->body = rect(o->text_x, cursor, o->text_w, 0);
    o->body_lines_shown = 0;
    if (lines > 0) {
        TAKE(pad_y, pad_top);
        const int avail = imax(0, limit - cursor);
        const int fit_lines = imin(lines, avail / line_h);
        lines_h = fit_lines * line_h;
        o->body = rect(o->text_x, cursor, o->text_w, lines_h);
        o->body_lines_shown = fit_lines;
        cursor += lines_h;
        TAKE(pad_y, pad_top);
    }

    // The window around the selected row
    int first = 0;
    if (shown > 0) first = clampi(sel - shown / 2, 0, total_rows - shown);
    TAKE(shown * pitch, rows_h);
    o->list = rect(bx + edge, cursor - rows_h, w - 2 * edge, rows_h);
    o->row_pitch = pitch;
    o->total_rows = total_rows;
    o->first_row = first;
    o->shown_rows = shown;
    o->more_above = first > 0;
    o->more_below = first + shown < total_rows;

    TAKE(hint, hint_got);
    o->hint = rect(o->text_x, cursor - hint_got, o->text_w, hint_got);
#undef TAKE
    (void)pad_top;
}

bool flat_modal_row(const FlatModal *mod, int i, SDL_Rect *row) {
    if (i < 0 || i >= mod->shown_rows) return false;
    const long long y = (long long)i * mod->row_pitch;
    if (y >= mod->list.h) return false;
    const int h = (int)(mod->list.h - y < mod->row_pitch ? mod->list.h - y : mod->row_pitch);
    *row = (SDL_Rect){ mod->list.x, mod->list.y + (int)y, mod->list.w, h };
    return h > 0;
}

void flat_row_parts(const FlatMetrics *m, const SDL_Rect *row, bool icons, bool chevron, FlatRowParts *o) {
    const int gap = clampi(m->icon_gap, 0, FLAT_DIM_MAX);
    const int px = imin(clampi(m->pad_x, 0, FLAT_DIM_MAX), row->w / 2);
    int left = row->x + px, right = row->x + row->w - px;
    o->row = *row;
    o->bar = rect(row->x, row->y, imin(clampi(m->bar_w, 0, FLAT_DIM_MAX), row->w), row->h);
    o->icon = o->chevron = rect(0, 0, 0, 0);
    if (icons) {
        const int iw = imin(imin(clampi(m->icon, 0, FLAT_DIM_MAX), row->h), imax(0, right - left));
        o->icon = rect(left, row->y + (row->h - iw) / 2, iw, iw);
        left = imin(left + iw + (iw > 0 ? gap : 0), right);
    }
    if (chevron) {
        const int cw = imin(imin(clampi(m->chevron, 0, FLAT_DIM_MAX), row->h), imax(0, right - left));
        o->chevron = rect(right - cw, row->y + (row->h - cw) / 2, cw, cw);
        right = imax(left, right - cw - (cw > 0 ? gap : 0));
    }
    o->label = rect(left, row->y, right - left, row->h);
}

void flat_toast_layout(const FlatMetrics *m, int view_w, int view_h, int foot_h, int text_nat, int keep_clear, FlatToast *o) {
    const int W = clampi(view_w, 0, FLAT_DIM_MAX), H = clampi(view_h, 0, FLAT_DIM_MAX);
    const int foot = clampi(foot_h, 0, H);
    const int pad = clampi(m->toast_pad, 0, FLAT_DIM_MAX), bar_w = clampi(m->stripe, 0, FLAT_DIM_MAX);
    const int h = imin(clampi(m->toast_h, 0, FLAT_DIM_MAX), H);
    const long long side = 2LL * clampi(keep_clear, 0, FLAT_DIM_MAX);
    long long max_w = (long long)W - 2LL * clampi(m->margin, 0, FLAT_DIM_MAX) - side;
    if (max_w < 1) max_w = 1;
    long long w = (long long)clampi(text_nat, 0, FLAT_DIM_MAX) + 2LL * pad + bar_w;
    if (w > max_w) w = max_w;
    if (w > W) w = W;
    int y = H - foot - h - clampi(m->toast_gap, 0, FLAT_DIM_MAX);
    if (y < 0) y = 0;
    o->box = rect((W - (int)w) / 2, y, (int)w, h);
    o->bar = rect(o->box.x, o->box.y, imin(bar_w, (int)w), h);
    const int tx = o->box.x + bar_w + pad;
    const int tw = imax(0, (int)w - 2 * pad - bar_w);
    o->text = rect(tx, o->box.y, tw, h);
    o->ellipsis = clampi(text_nat, 0, FLAT_DIM_MAX) > tw;
}

void flat_progress_rects(const SDL_Rect *track, long long done, long long total, SDL_Rect *fill) {
    const int tw = clampi(track->w, 0, FLAT_DIM_MAX);      // (done * tw stays inside 64 bits)
    *fill = rect(track->x, track->y, 0, track->h);
    if (total <= 0 || tw == 0) return;
    if (done < 0) done = 0;
    if (done > total) done = total;
    // Keep done * tw inside 64 bits: shift both down while total is above 2^47 (total stays
    // positive, and the ratio changes by less than a pixel)
    while (total > (1LL << 47)) { total >>= 1; done >>= 1; }
    if (total <= 0) total = 1;
    const long long w = done * tw / total;
    fill->w = (int)(w > tw ? tw : w);
}
