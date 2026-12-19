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
    case DIAG_MATCH: return C_TEXT;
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

/* ---- scroll bars ----------------------------------------------------------------------- */

#define SB_HIT HXU_DP(12)       /* how near the edge the pointer takes a bar */
#define SB_MIN HXU_DP(24)       /* the shortest thumb */

/* a bar's track (start, length) and its thumb (start, length); 0 if it has none */
static int bar_geom(hxu_rect r, const sbars *b, int axis, hxu_unit *t0, hxu_unit *tl, hxu_unit *pos, hxu_unit *len) {
    int down = b->y && b->h > r.h, across = b->x && b->w > r.w - b->x0;
    hxu_unit content, view, at;
    if (axis == 1) {
        if (!down) return 0;
        *t0 = 0; *tl = r.h - (across ? SB_HIT : 0);
        content = b->h; view = r.h; at = *b->y;
    } else {
        if (!across) return 0;
        *t0 = b->x0; *tl = r.w - b->x0 - (down ? SB_HIT : 0);
        content = b->w; view = r.w - b->x0; at = *b->x;
    }
    if (*tl <= 0) return 0;
    *len = (hxu_unit)((int64_t)*tl * view / content);
    if (*len < SB_MIN) *len = SB_MIN;
    if (*len > *tl) *len = *tl;
    if (at > content - view) at = content - view;
    if (at < 0) at = 0;
    *pos = *t0 + (*tl > *len ? (hxu_unit)((int64_t)(*tl - *len) * at / (content - view)) : 0);
    return 1;
}

static int bar_at(hxu_rect r, const sbars *b, hxu_unit x, hxu_unit y) {
    hxu_unit t0, tl, pos, len;
    if (bar_geom(r, b, 1, &t0, &tl, &pos, &len) && x >= r.w - SB_HIT && x < r.w && y >= t0 && y < t0 + tl) return 1;
    if (bar_geom(r, b, 2, &t0, &tl, &pos, &len) && y >= r.h - SB_HIT && y < r.h && x >= t0 && x < t0 + tl) return 2;
    return 0;
}

void sbars_draw(app *a, hxu_surface *s, hxu_canvas *c, const sbars *b) {
    hxu_rect r = hxu_bounds(s);
    for (int axis = 1; axis <= 2; axis++) {
        hxu_unit t0, tl, pos, len;
        if (!bar_geom(r, b, axis, &t0, &tl, &pos, &len)) continue;
        int held = a->sb_drag_s == s && a->sb_drag == axis, hot = held || (a->sb_hot_s == s && a->sb_hot == axis);
        hxu_unit th = hot ? HXU_DP(8) : HXU_DP(4), edge = HXU_DP(2);
        hxu_color col = held ? 0xC0FFFFFFu : hot ? 0x90FFFFFFu : 0x60FFFFFFu;
        if (axis == 1) {
            if (hot) hxu_fill(c, (hxu_rect){ r.w - SB_HIT, t0, SB_HIT, tl }, 0, 0x18FFFFFFu);
            hxu_fill(c, (hxu_rect){ r.w - edge - th, pos, th, len }, th / 2, col);
        } else {
            if (hot) hxu_fill(c, (hxu_rect){ t0, r.h - SB_HIT, tl, SB_HIT }, 0, 0x18FFFFFFu);
            hxu_fill(c, (hxu_rect){ pos, r.h - edge - th, len, th }, th / 2, col);
        }
    }
}

/* the thumb's start at `at` less where it was taken: scroll to match */
static void drag_to(app *a, hxu_rect r, const sbars *b, hxu_unit at) {
    hxu_unit t0, tl, pos, len;
    int axis = a->sb_drag;
    if (!bar_geom(r, b, axis, &t0, &tl, &pos, &len) || tl <= len) return;
    hxu_unit p = at - a->sb_grab;
    if (p < t0) p = t0;
    if (p > t0 + tl - len) p = t0 + tl - len;
    hxu_unit room = axis == 1 ? b->h - r.h : b->w - (r.w - b->x0);
    hxu_unit v = (hxu_unit)((int64_t)(p - t0) * room / (tl - len));
    if (axis == 1) *b->y = v; else *b->x = v;
}

int sbars_on(app *a, hxu_surface *s, hxu_event *e, const sbars *b) {
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_rect r = hxu_bounds(s);
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_POINTER_DOWN: {
        int axis = p->button == HXU_BUTTON_LEFT ? bar_at(r, b, p->x, p->y) : 0;
        if (!axis) return 0;
        hxu_unit t0, tl, pos, len, at = axis == 1 ? p->y : p->x;
        bar_geom(r, b, axis, &t0, &tl, &pos, &len);
        a->sb_grab = at >= pos && at < pos + len ? at - pos : len / 2;   /* off the thumb: it jumps there */
        a->sb_drag = axis;
        a->sb_drag_s = s;
        drag_to(a, r, b, at);
        hxu_invalidate(s);
        return 2;
    }
    case HXU_EV_POINTER_MOVE:
        if (a->sb_drag_s == s) {
            if (!(p->buttons & 1)) { a->sb_drag_s = NULL; a->sb_drag = 0; hxu_invalidate(s); return 1; }
            drag_to(a, r, b, a->sb_drag == 1 ? p->y : p->x);
            hxu_invalidate(s);
            return 2;
        } else {
            int axis = p->buttons ? 0 : bar_at(r, b, p->x, p->y);
            int was = a->sb_hot_s == s ? a->sb_hot : 0;
            if (axis != was) {
                a->sb_hot_s = axis ? s : NULL;
                a->sb_hot = axis;
                hxu_set_cursor(a->ui, axis ? HXU_CURSOR_ARROW : b->cursor);
                hxu_invalidate(s);
            }
            return axis ? 1 : 0;
        }
    case HXU_EV_POINTER_UP:
        if (a->sb_drag_s != s) return 0;
        a->sb_drag_s = NULL;
        a->sb_drag = 0;
        a->sb_hot = bar_at(r, b, p->x, p->y);
        a->sb_hot_s = a->sb_hot ? s : NULL;
        if (!a->sb_hot) hxu_set_cursor(a->ui, b->cursor);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_LEAVE:
        if (a->sb_hot_s == s) { a->sb_hot_s = NULL; a->sb_hot = 0; hxu_invalidate(s); }
        return 0;
    }
    return 0;
}

/* a pane: a clipping surface with a body that draws and gets the events */
static hxu_surface *pane_body(hxu_surface *pane, const char *name, hxu_draw_fn draw, hxu_handler on, app *a, uint32_t flags) {
    return hxu_surface_new(pane, &(hxu_surface_desc){ .name = name, .anchor = HXU_STRETCH,
        .draw = draw, .on = on, .user = a, .flags = flags });
}

/* ---- the file tree ------------------------------------------------------------------- */

static hxu_unit tree_height(app *a) {                   /* room under the last row for the bar along the bottom */
    int across = a->tree_body && a->w->tree_w > hxu_bounds(a->tree_body).w;
    return a->w->nrows * a->row_h + PAD + (across ? HXU_DP(12) : 0);
}

void tree_refresh(app *a) {
    free(a->w->rows);
    a->w->nrows = ftree_project_rows(a->w->tree, &a->w->rows);
    a->w->tree_w = 0;                                   /* the widest row: indent, box, name, the unsaved dot and "test" */
    for (int i = 0; a->sans && i < a->w->nrows; i++) {
        fnode *n = a->w->rows[i];
        hxu_unit w = PAD + n->depth * HXU_DP(14) + TICK + HXU_DP(6) + text_width(a->sans, a->fs, n->name) + HXU_DP(18) + PAD;
        if (n->kind == FILE_TEST) w += text_width(a->sans, HXU_DP(10), "test");
        if (w > a->w->tree_w) a->w->tree_w = w;
    }
    if (a->tree_body) {
        clamp_scroll(&a->w->tree_scroll, tree_height(a), hxu_bounds(a->tree_body).h);
        clamp_scroll(&a->w->tree_x, a->w->tree_w, hxu_bounds(a->tree_body).w);
        hxu_invalidate(a->tree_body);
    }
}

static sbars tree_bars(app *a) { return (sbars){ .y = &a->w->tree_scroll, .h = tree_height(a), .x = &a->w->tree_x, .w = a->w->tree_w }; }

static void tree_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    int first = a->w->tree_scroll / a->row_h;
    for (int i = first; i < a->w->nrows; i++) {
        hxu_unit y = i * a->row_h - a->w->tree_scroll + PAD / 2;
        if (y > b.h) break;
        fnode *n = a->w->rows[i];
        if (a->w->selected && !strcmp(a->w->selected, n->rel)) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_SEL);
        else if (i == a->tree_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit x = PAD + n->depth * HXU_DP(14) - a->w->tree_x;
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
        if (n->kind != FILE_OTHER && !a->w->proj.cargo) {                    /* the include box (cargo decides for itself) */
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
        hxu_unit after = tx + w + HXU_DP(6);
        doc *d = doc_find(a, n->rel);
        if (d && ed_modified(&d->ed)) {                                     /* unsaved */
            hxu_fill_ellipse(c, (hxu_rect){ after, y + a->row_h / 2 - HXU_DP(3), HXU_DP(6), HXU_DP(6) }, C_WARN);
            after += HXU_DP(12);
        }
        if (n->kind == FILE_TEST)
            hxu_draw_text(c, a->sans, HXU_DP(10), after, base, "test", -1, C_TEST);
    }
    sbars sb = tree_bars(a);
    sbars_draw(a, s, c, &sb);
}

static int tree_row_at(app *a, hxu_unit y) {
    int i = (y + a->w->tree_scroll - PAD / 2) / a->row_h;
    return y + a->w->tree_scroll < PAD / 2 || i >= a->w->nrows ? -1 : i;
}

static int tree_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    sbars sb = tree_bars(a);
    if (sbars_on(a, s, e, &sb)) { if (a->tree_hover >= 0) { a->tree_hover = -1; hxu_invalidate(s); } return 1; }
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL:
    {
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        scroll_by(&a->w->tree_scroll, dy, 3 * a->row_h, tree_height(a), hxu_bounds(s).h);
        scroll_by(&a->w->tree_x, dx, 6 * a->char_w, a->w->tree_w, hxu_bounds(s).w);
    }
        a->tree_hover = tree_row_at(a, p->y);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_MOVE: {
        int h = tree_row_at(a, p->y);
        if (h != a->tree_hover) { a->tree_hover = h; hxu_invalidate(s); }
        return 1;
    }
    case HXU_EV_LEAVE: a->tree_hover = -1; hxu_invalidate(s); return 1;
    case HXU_EV_RESIZE:
        clamp_scroll(&a->w->tree_scroll, tree_height(a), hxu_bounds(s).h);
        clamp_scroll(&a->w->tree_x, a->w->tree_w, hxu_bounds(s).w);
        return 0;
    case HXU_EV_POINTER_DOWN: {
        int i = tree_row_at(a, p->y);
        if (p->button == HXU_BUTTON_RIGHT) {            /* the same menu as the file browser's */
            fnode *n = i >= 0 ? a->w->rows[i] : NULL;
            if (n && n->outside && n->is_dir) return 1;
            char *path = !n ? xstrdup(a->w->proj.root) : n->rel[0] == '/' ? xstrdup(n->rel) : xprintf("%s/%s", a->w->proj.root, n->rel);
            char *real = n && n->outside ? realpath(path, NULL) : NULL;
            file_menu(a, real ? real : path, n ? n->is_dir : 1, p->gx, p->gy, 0);
            free(real); free(path);
            return 1;
        }
        if (i < 0 || p->button != HXU_BUTTON_LEFT) return 1;
        fnode *n = a->w->rows[i];
        if (n->is_dir) { n->expanded = !n->expanded; tree_refresh(a); return 1; }
        hxu_unit x = PAD + n->depth * HXU_DP(14) - a->w->tree_x;
        if (n->outside && n->kind != FILE_OTHER && p->x >= x - HXU_DP(4) && p->x < x + TICK + HXU_DP(4)) {
            app_status(a, DIAG_NOTE, "%s is a source = line in the project file: take the line out to leave it out", n->rel);
            return 1;
        }
        if (n->kind != FILE_OTHER && !a->w->proj.cargo && p->x >= x - HXU_DP(4) && p->x < x + TICK + HXU_DP(4)) {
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

static void proj_head_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit base = (b.h + a->ascent) / 2 - HXU_DP(2);
    hxu_draw_text(c, a->sans, HXU_DP(11), HXU_DP(10), base, "PROJECT", -1, C_DIM);
    hxu_unit w = text_width(a->sans, HXU_DP(11), "PROJECT") + HXU_DP(8);
    hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(10) + w, base, a->w->proj.name, -1, C_FAINT);
}

void tree_build(app *a, hxu_surface *pane) {
    a->tree_hover = -1;
    a->proj_head = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "project-head", .draw = proj_head_draw, .user = a });
    a->tree_body = pane_body(pane, "tree", tree_draw, tree_on, a, 0);
    tree_refresh(a);
}

/* ---- the output pane ------------------------------------------------------------------ */

#define OUT_MAX 50000

void out_clear(app *a) {
    for (int i = 0; i < a->w->nout; i++) free(a->w->out[i].text);
    a->w->nout = 0;
    a->w->out_scroll = a->w->out_x = 0;
    a->w->out_cols = 0;
    a->out_hover = -1;
    a->w->out_follow = 1;
    if (a->out_body) hxu_invalidate(a->out_body);
}

static hxu_unit out_width(app *a) { return PAD * 2 + a->w->out_cols * a->char_w; }
static hxu_unit out_height(app *a) {                    /* room under the last line for the bar along the bottom */
    int across = a->out_body && out_width(a) > hxu_bounds(a->out_body).w;
    return a->w->nout * a->row_h + PAD + (across ? HXU_DP(12) : 0);
}

static void out_scroll_end(app *a) {
    if (!a->out_body) return;
    hxu_unit view = hxu_bounds(a->out_body).h;
    if (a->w->out_follow) a->w->out_scroll = out_height(a) - view;
    clamp_scroll(&a->w->out_scroll, out_height(a), view);
    hxu_invalidate(a->out_body);
}

void out_add_at(app *a, const char *line, int kind, const char *file, int ln, int col) {
    out_add(a, line);
    diag *d = &a->w->out[a->w->nout - 1].d;
    d->kind = kind; d->line = ln; d->col = col;
    snprintf(d->file, sizeof d->file, "%s", file);
    out_scroll_end(a);
}

void out_add(app *a, const char *line) {
    if (a->w->nout == OUT_MAX) {                            /* keep the newest */
        free(a->w->out[0].text);
        memmove(a->w->out, a->w->out + 1, sizeof *a->w->out * (OUT_MAX - 1));
        a->w->nout--;
    }
    if (a->w->nout == a->w->capout) { a->w->capout = a->w->capout ? a->w->capout * 2 : 256; a->w->out = xrealloc(a->w->out, sizeof *a->w->out * (size_t)a->w->capout); }
    out_line *o = &a->w->out[a->w->nout++];
    o->text = xstrdup(line);
    o->d = diag_parse(line);
    int cols = 0;                                           /* the mono font: a character each */
    for (const char *c = line; *c; c++) cols += ((unsigned char)*c & 0xC0) != 0x80;
    if (cols > a->w->out_cols) a->w->out_cols = cols;
    if (a->out_body) {
        hxu_unit view = hxu_bounds(a->out_body).h;
        if (a->w->out_follow) a->w->out_scroll = out_height(a) - view;
        clamp_scroll(&a->w->out_scroll, out_height(a), view);
        hxu_invalidate(a->out_body);
    }
}

static sbars out_bars(app *a) { return (sbars){ .y = &a->w->out_scroll, .h = out_height(a), .x = &a->w->out_x, .w = out_width(a) }; }

static void out_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_BG);
    if (!a->w->nout) {
        hxu_draw_text(c, a->sans, a->fs, PAD * 2, PAD + a->ascent, "Build: Ctrl+B    Test: Ctrl+T    Debug: F5    Breakpoint: F9    Debug/Release: Ctrl+R", -1, C_FAINT);
        return;
    }
    for (int i = a->w->out_scroll / a->row_h; i < a->w->nout; i++) {
        hxu_unit y = PAD / 2 + i * a->row_h - a->w->out_scroll;
        if (y > b.h) break;
        out_line *o = &a->w->out[i];
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        int link = o->d.line > 0;
        if (link && i == a->out_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit x = PAD - a->w->out_x;
        hxu_unit w = hxu_draw_text(c, a->mono, a->fs, x, base, o->text, -1, diag_color(o->d.kind));
        if (link && i == a->out_hover)
            hxu_line(c, x, base + HXU_DP(2), x + w, base + HXU_DP(2), HXU_DP(1), HXU_CAP_BUTT, diag_color(o->d.kind));
    }
    sbars sb = out_bars(a);
    sbars_draw(a, s, c, &sb);
}

static int out_row_at(app *a, hxu_unit y) {
    int i = (y + a->w->out_scroll - PAD / 2) / a->row_h;
    return i < 0 || i >= a->w->nout ? -1 : i;
}

static int out_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    sbars sb = out_bars(a);
    int took = sbars_on(a, s, e, &sb);
    if (took == 2) a->w->out_follow = a->w->out_scroll >= out_height(a) - hxu_bounds(s).h - a->row_h;   /* back at the end: follow again */
    if (took) { if (a->out_hover >= 0) { a->out_hover = -1; hxu_invalidate(s); } return 1; }
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL: {
        hxu_unit view = hxu_bounds(s).h;
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        scroll_by(&a->w->out_scroll, dy, 3 * a->row_h, out_height(a), view);
        scroll_by(&a->w->out_x, dx, 6 * a->char_w, out_width(a), hxu_bounds(s).w);
        a->w->out_follow = a->w->out_scroll >= out_height(a) - view - a->row_h;   /* back at the end: follow again */
        hxu_invalidate(s);
        return 1;
    }
    case HXU_EV_POINTER_MOVE: {
        int h = out_row_at(a, p->y);
        if (h != a->out_hover) {
            a->out_hover = h;
            hxu_set_cursor(a->ui, h >= 0 && a->w->out[h].d.line > 0 ? HXU_CURSOR_HAND : HXU_CURSOR_ARROW);
            hxu_invalidate(s);
        }
        return 1;
    }
    case HXU_EV_LEAVE: a->out_hover = -1; hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = out_row_at(a, p->y);
        if (i >= 0 && a->w->out[i].d.line > 0) app_open(a, a->w->out[i].d.file, a->w->out[i].d.line);
        return 1;
    }
    case HXU_EV_RESIZE:
        if (a->w->out_follow) a->w->out_scroll = out_height(a) - hxu_bounds(s).h;
        clamp_scroll(&a->w->out_scroll, out_height(a), hxu_bounds(s).h);
        clamp_scroll(&a->w->out_x, out_width(a), hxu_bounds(s).w);
        return 0;
    }
    return 0;
}

void out_build(app *a, hxu_surface *pane) {
    a->out_hover = -1;
    a->w->out_follow = 1;
    a->out_body = pane_body(pane, "output", out_draw, out_on, a, 0);
}
