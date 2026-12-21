// explorer_layout.c — geometry, scroll, scrollbar, header/footer fitting and row look of
// the explorer's Flat render (pure computation; see explorer_layout.h)
#include "explorer_layout.h"

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void exp_metrics(const UiScale *ui, int list_fh, int head_h, int foot_h, ExpMetrics *o) {
    o->item_h   = (list_fh > 0 ? list_fh : ui->font_px[UI_FONT_LIST]) + ui_scale_len(ui, 6);
    o->head_h   = head_h;
    o->foot_h   = foot_h;
    o->inset    = ui_scale_len(ui, 5);
    o->icon_pad = ui_scale_len(ui, 3);
    o->icon_gap = ui_scale_len(ui, 10);
    o->sb_w     = ui_scale_len(ui, 4);
    o->sb_pad   = ui_scale_len(ui, 2);
    o->rule     = ui_scale_len(ui, 1);
    o->thumb_min = imax(o->item_h / 2, ui_scale_len(ui, 12));
    o->gap      = ui_scale_len(ui, 16);
    o->min_path = ui_scale_len(ui, 40);
    o->min_name = ui_scale_len(ui, 80);
    o->bar_w    = ui_scale_len(ui, 3);
    o->check_sz = imax(ui_scale_len(ui, 10), o->item_h * 4 / 10);
    o->check_gap = ui_scale_len(ui, 8);
    o->underline_h = ui_scale_len(ui, 2);
    o->foot_check_sz  = imax(ui_scale_len(ui, 8), foot_h * 36 / 100);
    o->foot_check_gap = ui_scale_len(ui, 6);
}

// A check mark box: not larger than a row or a pane
static int check_box(const ExpMetrics *m, int item_h, int pane_w) {
    return imin(imin(clampi(m->check_sz, 0, EXP_DIM_MAX), item_h), pane_w);
}

void exp_layout_compute(int w, int h, bool single, const ExpMetrics *m, ExpLayout *o) {
    const int W = clampi(w, 0, EXP_DIM_MAX), H = clampi(h, 0, EXP_DIM_MAX);
    o->w = W; o->h = H;
    const int foot = clampi(m->foot_h, 0, H);
    const int head = clampi(m->head_h, 0, H - foot);
    const int list_h = H - foot - head;
    const int item_h = clampi(m->item_h, 1, EXP_DIM_MAX);
    const int inset = clampi(m->inset, 0, EXP_DIM_MAX), rule = clampi(m->rule, 0, EXP_DIM_MAX);

    o->item_h = item_h;
    o->panes = single ? 1 : 2;
    const int narrow = single ? W : W / 2;                       // the narrowest pane
    o->icon_size = imin(imin(imax(8, item_h - 2 * clampi(m->icon_pad, 0, EXP_DIM_MAX)), item_h), narrow);
    o->whole_rows = list_h / item_h;
    o->page_rows = imax(1, o->whole_rows);
    o->partial_px = list_h % item_h;
    o->foot.x = 0; o->foot.y = H - foot; o->foot.w = W; o->foot.h = foot;

    for (int p = 0; p < EXP_MAX_PANES; p++) {
        ExpPane *pn = &o->pane[p];
        if (p >= o->panes) { *pn = (ExpPane){ {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 0 }; continue; }
        const int x  = (single || p == 0) ? 0 : W / 2;
        const int pw = single ? W : (p == 0 ? W / 2 : W - W / 2);
        pn->area = (SDL_Rect){ x, 0, pw, H - foot };
        pn->head = (SDL_Rect){ x, 0, pw, head };
        pn->list = (SDL_Rect){ x, head, pw, list_h };
        const int lane = imin(clampi(m->sb_w, 0, EXP_DIM_MAX), pw);
        const int pad  = imin(clampi(m->sb_pad, 0, EXP_DIM_MAX), pw - lane);
        pn->track = (SDL_Rect){ x + pw - lane - pad, head, lane, list_h };
        pn->icon_x = x + imin(inset, pw - o->icon_size);
        pn->text_x = imin(pn->icon_x + o->icon_size + clampi(m->icon_gap, 0, EXP_DIM_MAX), x + pw);
        pn->text_max = imax(0, pn->track.x - pn->text_x);
        const int ck = check_box(m, item_h, pw);
        pn->check_x = imax(x, pn->track.x - clampi(m->check_gap, 0, EXP_DIM_MAX) - ck);
        pn->text_max_marked = imax(0, pn->check_x - pn->text_x - clampi(m->check_gap, 0, EXP_DIM_MAX));
    }
    o->divider = (SDL_Rect){ 0, 0, 0, 0 };
    if (!single) {
        const int x = W / 2;
        o->divider = (SDL_Rect){ x, 0, imin(rule, W - x), H - foot };
    }
}

int exp_rows_to_draw(const ExpLayout *l) {
    return l->whole_rows + (l->partial_px > 0 ? 1 : 0);
}

void exp_row_parts(const ExpLayout *l, const ExpMetrics *m, int slot, int r, bool marked, ExpRow *o) {
    const ExpPane *pn = &l->pane[slot < 0 ? 0 : slot >= EXP_MAX_PANES ? EXP_MAX_PANES - 1 : slot];
    const int y = pn->list.y + r * l->item_h;
    o->row  = (SDL_Rect){ pn->list.x, y, pn->list.w, l->item_h };
    // The accent bar starts where the divider ends in a right-hand pane (the divider is drawn
    // over that pane's left edge), so it keeps its full width
    const int lead = (slot > 0 && l->panes == 2) ? imin(l->divider.w, pn->list.w) : 0;
    o->bar  = (SDL_Rect){ pn->list.x + lead, y, imin(clampi(m->bar_w, 0, EXP_DIM_MAX), pn->list.w - lead), l->item_h };
    o->icon = (SDL_Rect){ pn->icon_x, y + (l->item_h - l->icon_size) / 2, l->icon_size, l->icon_size };
    o->text = (SDL_Rect){ pn->text_x, y, marked ? pn->text_max_marked : pn->text_max, l->item_h };
    o->check = (SDL_Rect){ 0, 0, 0, 0 };
    if (marked) {
        const int ck = check_box(m, l->item_h, pn->list.w);
        o->check = (SDL_Rect){ pn->check_x, y + (l->item_h - ck) / 2, ck, ck };
    }
}

int exp_scroll_top(int sel, int page, int prev_top) {
    int top = prev_top;
    if (sel >= top + page) top = sel - page + 1;
    if (sel < top)         top = sel;
    return top;
}

bool exp_scrollbar(const SDL_Rect *track, int count, int page, int top, int thumb_min, SDL_Rect *thumb) {
    if (page < 1) page = 1;
    if (count <= page || track->h <= 0 || track->w <= 0) return false;
    long long th = (long long)track->h * page / count;
    int thumb_h = (int)th;
    if (thumb_h < thumb_min) thumb_h = thumb_min;
    if (thumb_h > track->h) thumb_h = track->h;
    if (thumb_h < 1) thumb_h = 1;
    const int max_top = count - page;
    top = clampi(top, 0, max_top);
    const int travel = track->h - thumb_h;
    thumb->x = track->x; thumb->w = track->w;
    thumb->y = track->y + (int)((long long)travel * top / max_top);
    thumb->h = thumb_h;
    return true;
}

void exp_header_layout(const ExpPane *pane, int title_nat, int path_nat, const ExpMetrics *m, ExpHeader *o) {
    const int pane_w = clampi(pane->head.w, 0, EXP_DIM_MAX);
    const int inset = imin(clampi(m->inset, 0, EXP_DIM_MAX), pane_w / 2);
    const int avail = pane_w - 2 * inset;
    const int gap = clampi(m->gap, 0, EXP_DIM_MAX);
    title_nat = clampi(title_nat, 0, EXP_DIM_MAX);
    path_nat  = clampi(path_nat, 0, EXP_DIM_MAX);
    o->title_x = pane->head.x + inset;
    o->title_w = imin(title_nat, avail);
    o->path_x = -1; o->path_w = 0;
    const int rest = avail - o->title_w - gap;
    if (path_nat > 0 && rest >= imax(1, m->min_path)) {
        o->path_x = o->title_x + o->title_w + gap;
        o->path_w = imin(path_nat, rest);
    }
    const int ul = imin(clampi(m->underline_h, 0, EXP_DIM_MAX), pane->head.h);
    o->underline = (SDL_Rect){ o->title_x, pane->head.y + pane->head.h - ul, o->title_w, ul };
}

void exp_footer_layout(const ExpLayout *l, int name_nat, int size_nat, int index_nat, bool has_marked,
                       int marked_nat, const ExpMetrics *m, ExpFooter *o) {
    const int w = clampi(l->w, 0, EXP_DIM_MAX);
    const int gap = clampi(m->gap, 0, EXP_DIM_MAX);
    const int margin = imin(gap * 3 / 4, w / 2);                 // from the screen edges (len(12))
    const int avail = w - 2 * margin;
    size_nat   = clampi(size_nat, 0, avail);
    index_nat  = clampi(index_nat, 0, avail);
    marked_nat = has_marked ? clampi(marked_nat, 0, avail) : 0;
    name_nat   = clampi(name_nat, 0, EXP_DIM_MAX);

    // The marked item is shown whenever there are marked entries, whatever its width;
    // the size and the index only if they have something to show
    bool show_size = size_nat > 0, show_index = index_nat > 0;
    const bool show_marked = has_marked;
    // What the name keeps: the line less the right items, each with a gap before it
#define NAME_ROOM() (avail - (show_size ? size_nat + gap : 0) - (show_index ? index_nat + gap : 0) \
                           - (show_marked ? marked_nat + gap : 0))
    int name_room = NAME_ROOM();
    if (name_room < m->min_name && show_size)  { show_size = false;  name_room = NAME_ROOM(); }   // size first,
    if (name_room < m->min_name && show_index) { show_index = false; name_room = NAME_ROOM(); }   // then the index
#undef NAME_ROOM                                                                                  // never the marked item
    o->name_x = margin;
    o->name_w = imin(imax(0, name_room), name_nat);
    o->show_size = show_size; o->show_index = show_index; o->show_marked = show_marked;
    int cursor = margin + avail;
    o->marked_x = o->index_x = o->size_x = -1;
    if (show_marked) { cursor -= marked_nat; o->marked_x = cursor; cursor -= gap; }
    if (show_index)  { cursor -= index_nat;  o->index_x  = cursor; cursor -= gap; }
    if (show_size)   { cursor -= size_nat;   o->size_x   = cursor; }
    if (o->marked_x >= 0 && o->marked_x < margin) o->marked_x = margin;
    if (o->index_x  >= 0 && o->index_x  < margin) o->index_x  = margin;
    if (o->size_x   >= 0 && o->size_x   < margin) o->size_x   = margin;

    // The marked item: the check mark box at its left, the count after it
    o->check = (SDL_Rect){ 0, 0, 0, 0 };
    o->count_x = -1;
    if (show_marked) {
        const int ck = imin(imin(clampi(m->foot_check_sz, 0, EXP_DIM_MAX), l->foot.h), marked_nat);
        o->check = (SDL_Rect){ o->marked_x, l->foot.y + (l->foot.h - ck) / 2, ck, ck };
        o->count_x = imin(o->marked_x + ck + clampi(m->foot_check_gap, 0, EXP_DIM_MAX), margin + avail);
    }
}

ExpLook exp_row_look(unsigned flags) {
    if (flags & EXP_ROW_CUT)      return EXP_LOOK_CUT;
    if (flags & EXP_ROW_COPIED)   return EXP_LOOK_COPIED;
    if (flags & EXP_ROW_MARKED)   return EXP_LOOK_MARKED;
    if (flags & EXP_ROW_SELECTED) return EXP_LOOK_SELECTED;
    if (flags & EXP_ROW_LINK)     return EXP_LOOK_LINK;
    return EXP_LOOK_TEXT;
}

SDL_Color exp_look_colour(const FlatPalette *p, ExpLook look, bool on_selected_row) {
    switch (look) {
    case EXP_LOOK_CUT:      return on_selected_row ? p->sel_dim : p->cut;
    case EXP_LOOK_COPIED:   return on_selected_row ? p->sel_link : p->link;
    case EXP_LOOK_MARKED:   return on_selected_row ? p->sel_marked : p->marked;
    case EXP_LOOK_SELECTED: return p->sel_text;
    case EXP_LOOK_LINK:     return on_selected_row ? p->sel_link : p->link;
    case EXP_LOOK_TEXT:     break;
    }
    return on_selected_row ? p->sel_text : p->text;
}
