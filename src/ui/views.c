/* views.c -- the file tree, the code view and the output pane. Each draws only the rows
 * that show; scrolling moves which rows those are. */
#define _XOPEN_SOURCE 700
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAD   HXU_DP(8)
#define TICK  HXU_DP(12)        /* the include box */

hxu_unit text_width(hxu_font *f, hxu_unit size, const char *s) { return hxu_text_measure(f, size, s, -1).width; }

hxu_color diag_color(int kind) {
    switch (kind) {
    case DIAG_ERROR: case DIAG_FAIL: return C_ERROR;
    case DIAG_WARNING: return C_WARN;
    case DIAG_NOTE: return C_DIM;
    case DIAG_OK: return C_OK;
    default: return C_TEXT;
    }
}

/* wheel is in 120ths of a notch; a notch scrolls `step` */
void scroll_by(hxu_unit *scroll, int32_t wheel, hxu_unit step, hxu_unit content, hxu_unit view) {
    int64_t s = *scroll + (int64_t)wheel * step / 120;
    int64_t max = content - view;
    if (s > max) s = max;
    if (s < 0) s = 0;
    *scroll = (hxu_unit)s;
}

static void clamp_scroll(hxu_unit *scroll, hxu_unit content, hxu_unit view) { scroll_by(scroll, 0, 0, content, view); }

/* a thin bar on the right showing where the view is */
static void scrollbar(hxu_canvas *c, hxu_rect b, hxu_unit scroll, hxu_unit content) {
    if (content <= b.h) return;
    hxu_unit h = (hxu_unit)((int64_t)b.h * b.h / content);
    if (h < HXU_DP(20)) h = HXU_DP(20);
    hxu_unit y = (hxu_unit)((int64_t)(b.h - h) * scroll / (content - b.h));
    hxu_fill(c, (hxu_rect){ b.w - HXU_DP(6), y, HXU_DP(4), h }, HXU_DP(2), 0x60FFFFFFu);
}

/* a pane: a clipping surface with a body that draws and gets the events */
static hxu_surface *pane_body(hxu_surface *pane, const char *name, hxu_draw_fn draw, hxu_handler on, app *a, uint32_t flags) {
    return hxu_surface_new(pane, &(hxu_surface_desc){ .name = name, .anchor = HXU_STRETCH,
        .draw = draw, .on = on, .user = a, .flags = flags });
}

/* ---- the file tree ------------------------------------------------------------------- */

void tree_refresh(app *a) {
    free(a->rows);
    a->nrows = ftree_rows(a->tree, &a->rows);
    if (a->tree_body) {
        clamp_scroll(&a->tree_scroll, a->nrows * a->row_h + PAD, hxu_bounds(a->tree_body).h);
        hxu_invalidate(a->tree_body);
    }
}

static void tree_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    int first = a->tree_scroll / a->row_h;
    for (int i = first; i < a->nrows; i++) {
        hxu_unit y = i * a->row_h - a->tree_scroll + PAD / 2;
        if (y > b.h) break;
        fnode *n = a->rows[i];
        if (a->selected && !strcmp(a->selected, n->rel)) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_SEL);
        else if (i == a->tree_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit x = PAD + n->depth * HXU_DP(14);
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        if (n->is_dir) {
            hxu_unit cx = x + HXU_DP(5), cy = y + a->row_h / 2;            /* a chevron */
            if (n->expanded) {
                hxu_line(c, cx - HXU_DP(4), cy - HXU_DP(2), cx, cy + HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
                hxu_line(c, cx, cy + HXU_DP(2), cx + HXU_DP(4), cy - HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
            } else {
                hxu_line(c, cx - HXU_DP(2), cy - HXU_DP(4), cx + HXU_DP(2), cy, HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
                hxu_line(c, cx + HXU_DP(2), cy, cx - HXU_DP(2), cy + HXU_DP(4), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
            }
            hxu_draw_text(c, a->sans, a->fs, x + TICK + HXU_DP(6), base, n->name, -1, C_TEXT);
            continue;
        }
        hxu_color col = C_DIM;
        if (n->kind != FILE_OTHER) {                                          /* the include box */
            hxu_rect box = { x, y + (a->row_h - TICK) / 2, TICK, TICK };
            if (n->kind == FILE_EXCLUDED) hxu_stroke(c, box, HXU_DP(3), HXU_DP(1.5), C_FAINT);
            else {
                hxu_fill(c, box, HXU_DP(3), n->kind == FILE_TEST ? C_TEST : C_ACCENT);
                hxu_line(c, box.x + HXU_DP(3), box.y + HXU_DP(6), box.x + HXU_DP(5), box.y + HXU_DP(8.5), HXU_DP(1.5), HXU_CAP_ROUND, 0xFFFFFFFFu);
                hxu_line(c, box.x + HXU_DP(5), box.y + HXU_DP(8.5), box.x + HXU_DP(9), box.y + HXU_DP(3.5), HXU_DP(1.5), HXU_CAP_ROUND, 0xFFFFFFFFu);
            }
            col = n->kind == FILE_EXCLUDED ? C_FAINT : C_TEXT;
        }
        hxu_unit tx = x + TICK + HXU_DP(6);
        hxu_unit w = hxu_draw_text(c, a->sans, a->fs, tx, base, n->name, -1, col);
        if (n->kind == FILE_EXCLUDED)                                         /* struck through */
            hxu_line(c, tx, base - a->ascent / 3, tx + w, base - a->ascent / 3, HXU_DP(1), HXU_CAP_BUTT, C_FAINT);
        if (n->kind == FILE_TEST)
            hxu_draw_text(c, a->sans, HXU_DP(10), tx + w + HXU_DP(6), base, "test", -1, C_TEST);
    }
    scrollbar(c, b, a->tree_scroll, a->nrows * a->row_h + PAD);
}

static int tree_row_at(app *a, hxu_unit y) {
    int i = (y + a->tree_scroll - PAD / 2) / a->row_h;
    return y + a->tree_scroll < PAD / 2 || i >= a->nrows ? -1 : i;
}

static int tree_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL:
        scroll_by(&a->tree_scroll, p->wheel_y, 3 * a->row_h, a->nrows * a->row_h + PAD, hxu_bounds(s).h);
        a->tree_hover = tree_row_at(a, p->y);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_MOVE: {
        int h = tree_row_at(a, p->y);
        if (h != a->tree_hover) { a->tree_hover = h; hxu_invalidate(s); }
        return 1;
    }
    case HXU_EV_LEAVE: a->tree_hover = -1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = tree_row_at(a, p->y);
        if (i < 0 || p->button != HXU_BUTTON_LEFT) return 1;
        fnode *n = a->rows[i];
        if (n->is_dir) { n->expanded = !n->expanded; tree_refresh(a); return 1; }
        hxu_unit x = PAD + n->depth * HXU_DP(14);
        if (n->kind != FILE_OTHER && p->x >= x - HXU_DP(4) && p->x < x + TICK + HXU_DP(4)) {
            char *rel = xstrdup(n->rel);                 /* the tree is rebuilt under it */
            app_toggle_exclude(a, rel);
            free(rel);
            return 1;
        }
        app_open(a, n->rel, 0);
        return 1;
    }
    }
    return 0;
}

void tree_build(app *a, hxu_surface *pane) {
    a->tree_hover = -1;
    a->tree_body = pane_body(pane, "tree", tree_draw, tree_on, a, 0);
    tree_refresh(a);
}

/* ---- the code view ------------------------------------------------------------------- */

static hxu_unit gutter_w(app *a) {
    int digits = 1;
    for (int n = a->doc.nlines; n >= 10; n /= 10) digits++;
    if (digits < 3) digits = 3;
    return PAD + digits * a->char_w + PAD;
}

static void code_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_BG);
    if (!a->doc_ok) {
        const char *msg = a->doc_rel && a->doc.binary ? "(a binary file)" : a->doc_rel ? "(can't read this file)" : "Pick a file on the left.";
        hxu_draw_text(c, a->sans, a->fs, PAD * 2, PAD * 2 + a->ascent, msg, -1, C_DIM);
        return;
    }
    hxu_unit gw = gutter_w(a), top = PAD / 2;
    int first = (a->code_y - top) / a->row_h;
    if (first < 0) first = 0;
    buf line = { 0 };
    char num[16];
    for (int i = first; i < a->doc.nlines; i++) {
        hxu_unit y = top + i * a->row_h - a->code_y;
        if (y > b.h) break;
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        if (i + 1 == a->mark_line) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_MARK);
        textdoc_line(&a->doc, i, 4, &line);
        if (line.n) hxu_draw_text(c, a->mono, a->fs, gw + PAD - a->code_x, base, line.s, (int)line.n, C_TEXT);
        hxu_fill(c, (hxu_rect){ 0, y, gw, a->row_h }, 0, i + 1 == a->mark_line ? C_MARK : C_BG);   /* over text scrolled under it */
        int n = snprintf(num, sizeof num, "%d", i + 1);
        hxu_draw_text(c, a->mono, a->fs, gw - PAD - n * a->char_w, base, num, n, i + 1 == a->mark_line ? C_TEXT : C_FAINT);
    }
    buf_free(&line);
    hxu_fill(c, (hxu_rect){ gw - HXU_DP(1), 0, HXU_DP(1), b.h }, 0, C_LINE);
    scrollbar(c, b, a->code_y, a->doc.nlines * a->row_h + a->row_h * 3);
}

static hxu_unit code_height(app *a) { return a->doc.nlines * a->row_h + a->row_h * 3; }

void code_scroll_to_line(app *a, int line) {
    hxu_unit view = hxu_bounds(a->code_body).h;
    a->code_y = (line - 1) * a->row_h - view / 3;         /* a third of the way down */
    a->code_x = 0;
    clamp_scroll(&a->code_y, code_height(a), view);
    hxu_invalidate(a->code_body);
}

static int code_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_unit view = hxu_bounds(s).h;
    if (e->type == HXU_EV_WHEEL) {
        hxu_pointer *p = e->data;
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        scroll_by(&a->code_y, dy, 3 * a->row_h, code_height(a), view);
        if (dx) { a->code_x += (hxu_unit)((int64_t)dx * 6 * a->char_w / 120); if (a->code_x < 0) a->code_x = 0; }
        hxu_invalidate(s);
        return 1;
    }
    if (e->type == HXU_EV_ENTER) { hxu_set_cursor(a->ui, HXU_CURSOR_TEXT); return 1; }
    if (e->type == HXU_EV_LEAVE) { hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); return 1; }
    if (e->type == HXU_EV_KEY_DOWN) {
        hxu_key *k = e->data;
        hxu_unit page = view - a->row_h * 2;
        hxu_unit step = k->key == HXU_KEY_UP ? -a->row_h : k->key == HXU_KEY_DOWN ? a->row_h
                      : k->key == HXU_KEY_PAGE_UP ? -page : k->key == HXU_KEY_PAGE_DOWN ? page : 0;
        if (k->key == HXU_KEY_HOME && (k->mods & HXU_MOD_CTRL)) a->code_y = 0, a->code_x = 0;
        else if (k->key == HXU_KEY_END && (k->mods & HXU_MOD_CTRL)) a->code_y = code_height(a);
        else if (k->key == HXU_KEY_LEFT || k->key == HXU_KEY_RIGHT) {
            a->code_x += (k->key == HXU_KEY_LEFT ? -4 : 4) * a->char_w;
            if (a->code_x < 0) a->code_x = 0;
        } else if (!step) return 0;
        a->code_y += step;
        clamp_scroll(&a->code_y, code_height(a), view);
        hxu_invalidate(s);
        return 1;
    }
    if (e->type == HXU_EV_RESIZE) { clamp_scroll(&a->code_y, code_height(a), view); return 0; }
    return 0;
}

void code_build(app *a, hxu_surface *pane) {
    a->code_body = pane_body(pane, "code", code_draw, code_on, a, HXU_FOCUSABLE);
}

/* ---- the output pane ------------------------------------------------------------------ */

#define OUT_MAX 50000

void out_clear(app *a) {
    for (int i = 0; i < a->nout; i++) free(a->out[i].text);
    a->nout = 0;
    a->out_scroll = 0;
    a->out_hover = -1;
    a->out_follow = 1;
    if (a->out_body) hxu_invalidate(a->out_body);
}

static hxu_unit out_height(app *a) { return a->nout * a->row_h + PAD; }

void out_add(app *a, const char *line) {
    if (a->nout == OUT_MAX) {                            /* keep the newest */
        free(a->out[0].text);
        memmove(a->out, a->out + 1, sizeof *a->out * (OUT_MAX - 1));
        a->nout--;
    }
    if (a->nout == a->capout) { a->capout = a->capout ? a->capout * 2 : 256; a->out = xrealloc(a->out, sizeof *a->out * (size_t)a->capout); }
    out_line *o = &a->out[a->nout++];
    o->text = xstrdup(line);
    o->d = diag_parse(line);
    if (a->out_body) {
        hxu_unit view = hxu_bounds(a->out_body).h;
        if (a->out_follow) a->out_scroll = out_height(a) - view;
        clamp_scroll(&a->out_scroll, out_height(a), view);
        hxu_invalidate(a->out_body);
    }
}

static void out_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_BG);
    if (!a->nout) {
        hxu_draw_text(c, a->sans, a->fs, PAD * 2, PAD + a->ascent, "Build: Ctrl+B    Test: Ctrl+T    Debug/Release: Ctrl+R", -1, C_FAINT);
        return;
    }
    for (int i = a->out_scroll / a->row_h; i < a->nout; i++) {
        hxu_unit y = PAD / 2 + i * a->row_h - a->out_scroll;
        if (y > b.h) break;
        out_line *o = &a->out[i];
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        int link = o->d.line > 0;
        if (link && i == a->out_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit w = hxu_draw_text(c, a->mono, a->fs, PAD, base, o->text, -1, diag_color(o->d.kind));
        if (link && i == a->out_hover)
            hxu_line(c, PAD, base + HXU_DP(2), PAD + w, base + HXU_DP(2), HXU_DP(1), HXU_CAP_BUTT, diag_color(o->d.kind));
    }
    scrollbar(c, b, a->out_scroll, out_height(a));
}

static int out_row_at(app *a, hxu_unit y) {
    int i = (y + a->out_scroll - PAD / 2) / a->row_h;
    return i < 0 || i >= a->nout ? -1 : i;
}

static int out_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL: {
        hxu_unit view = hxu_bounds(s).h;
        scroll_by(&a->out_scroll, p->wheel_y, 3 * a->row_h, out_height(a), view);
        a->out_follow = a->out_scroll >= out_height(a) - view - a->row_h;   /* back at the end: follow again */
        hxu_invalidate(s);
        return 1;
    }
    case HXU_EV_POINTER_MOVE: {
        int h = out_row_at(a, p->y);
        if (h != a->out_hover) {
            a->out_hover = h;
            hxu_set_cursor(a->ui, h >= 0 && a->out[h].d.line > 0 ? HXU_CURSOR_HAND : HXU_CURSOR_ARROW);
            hxu_invalidate(s);
        }
        return 1;
    }
    case HXU_EV_LEAVE: a->out_hover = -1; hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = out_row_at(a, p->y);
        if (i >= 0 && a->out[i].d.line > 0) app_open(a, a->out[i].d.file, a->out[i].d.line);
        return 1;
    }
    case HXU_EV_RESIZE:
        if (a->out_follow) a->out_scroll = out_height(a) - hxu_bounds(s).h;
        clamp_scroll(&a->out_scroll, out_height(a), hxu_bounds(s).h);
        return 0;
    }
    return 0;
}

void out_build(app *a, hxu_surface *pane) {
    a->out_hover = -1;
    a->out_follow = 1;
    a->out_body = pane_body(pane, "output", out_draw, out_on, a, 0);
}
