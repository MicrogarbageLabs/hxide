/* code.c -- the editor: drawing a document with its colours, selection and caret, the
 * keys and the mouse, open files, saving, the find bar and searching the project. */
#define _XOPEN_SOURCE 700
#include "hilite.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAD     HXU_DP(8)
#define BAR_H   HXU_DP(34)
#define BLINK   530000              /* us */

static const hxu_color HL_COLOR[HL_COUNT] = {
    [HL_TEXT] = C_TEXT, [HL_KEYWORD] = 0xFFCF8E6Du, [HL_TYPE] = 0xFF56A8F5u, [HL_STRING] = 0xFF6AAB73u,
    [HL_NUMBER] = 0xFF2AACB8u, [HL_COMMENT] = 0xFF7A7E85u, [HL_PREPROC] = 0xFFB3AE60u,
};

/* ---- open files -------------------------------------------------------------------------- */

doc *doc_find(app *a, const char *rel) {
    for (int i = 0; i < a->w->ndocs; i++) if (!strcmp(a->w->docs[i]->rel, rel)) return a->w->docs[i];
    return NULL;
}

static char *doc_path(app *a, const char *rel) { return rel[0] == '/' ? xstrdup(rel) : xprintf("%s/%s", a->w->proj.root, rel); }

char *doc_real_path(app *a, const char *rel) {
    char *p = doc_path(a, rel), *r = realpath(p, NULL);
    if (r) { free(p); return r; }
    return p;
}

static int doc_load(app *a, doc *d) {
    char *path = doc_path(a, d->rel);
    ed_free(&d->ed);
    ed_init(&d->ed);
    d->ok = ed_load(&d->ed, path) == 0 && !d->ed.binary;
    d->mtime = mtime_ns(path);
    d->hl_valid = 0;
    d->bp_n = d->ed.n;
    d->bp_caret = 0;
    free(path);
    return d->ok;
}

doc *doc_open(app *a, const char *rel) {
    doc *d = doc_find(a, rel);
    if (d) {                                           /* changed on disk, and not here: take theirs */
        char *path = doc_path(a, rel);
        int64_t t = mtime_ns(path);
        free(path);
        if (t != d->mtime && !ed_modified(&d->ed)) {
            epos keep = d->ed.cur;
            doc_load(a, d);
            ed_set_cursor(&d->ed, keep, 0);
            lang_edited(a, d);
            app_status(a, DIAG_NOTE, "%s changed on disk: reloaded", rel);
        }
        return d;
    }
    d = xmalloc(sizeof *d);
    memset(d, 0, sizeof *d);
    d->rel = xstrdup(rel);
    d->abs = doc_real_path(a, rel);
    d->lang = hl_lang(rel);
    ed_init(&d->ed);
    doc_load(a, d);
    a->w->docs = xrealloc(a->w->docs, sizeof *a->w->docs * (size_t)(a->w->ndocs + 1));
    a->w->docs[a->w->ndocs++] = d;
    lang_opened(a, d);
    return d;
}

void doc_close(app *a, doc *d) {
    if (ed_modified(&d->ed) && a->w->close_doc_warned != d) {
        a->w->close_doc_warned = d;
        app_status(a, DIAG_WARNING, "%s isn't saved: Ctrl+S saves it; Ctrl+W again closes it without saving", d->rel);
        return;
    }
    a->w->close_doc_warned = NULL;
    lang_closed(a, d);
    int at = 0;
    while (at < a->w->ndocs && a->w->docs[at] != d) at++;
    if (at == a->w->ndocs) return;
    memmove(a->w->docs + at, a->w->docs + at + 1, sizeof *a->w->docs * (size_t)(a->w->ndocs - at - 1));
    a->w->ndocs--;
    int was_cur = a->w->cur == d;
    char *rel = xstrdup(d->rel);
    ed_free(&d->ed); free(d->hl); free(d->rel); free(d->abs); free(d);
    if (was_cur) {
        a->w->cur = NULL;
        a->w->doc_rel = NULL;
        free(a->w->selected);
        a->w->selected = NULL;
        doc *back = NULL;                               /* the one used before it */
        for (int i = 0; i < a->w->ndocs; i++) if (!back || a->w->docs[i]->used > back->used) back = a->w->docs[i];
        if (back) app_open(a, back->rel, 0);
        else { hxu_window_title(a->ui, "hxide"); tree_refresh(a); code_changed(a); }
    }
    if (a->tabs) hxu_invalidate(a->tabs);
    app_status(a, DIAG_NONE, "closed %s", rel);
    free(rel);
}

static int read_again;                                 /* the last doc_save read the project file again */

int doc_save(app *a, doc *d) {
    read_again = 0;
    if (!d->ok) return -1;
    char *path = doc_path(a, d->rel);
    int rc = ed_save(&d->ed, path);
    d->mtime = mtime_ns(path);
    char *real = realpath(path, NULL), *pf = a->w->proj.file ? realpath(a->w->proj.file, NULL) : NULL;
    int is_proj = real && pf && !strcmp(real, pf);
    free(real); free(pf); free(path);
    if (rc) app_status(a, DIAG_ERROR, "can't save %s", d->rel);
    else lang_saved(a, d);
    if (!rc && is_proj) {                              /* the project file: its folders, targets and flags anew */
        char *t = a->w->proj.target ? xstrdup(a->w->proj.target) : NULL;
        int bad = app_set_target(a, t);
        if (bad && t) bad = app_set_target(a, NULL);   /* its target may be gone: the first one, then */
        if (!bad) app_status(a, DIAG_OK, "%s saved: the project is read again", d->rel);
        read_again = 1;
        free(t);
    }
    return rc;
}

/* Save, a person asked: says so, unless the project's own message (read again, or what's wrong in it) says more. */
int doc_save_say(app *a, doc *d) {
    int rc = doc_save(a, d);
    if (!rc && !read_again) app_status(a, DIAG_OK, "saved %s", d->rel);
    return rc;
}

int docs_modified(app *a) {
    int n = 0;
    for (int i = 0; i < a->w->ndocs; i++) n += ed_modified(&a->w->docs[i]->ed);
    return n;
}

int docs_save_all(app *a) {
    int n = 0;
    for (int i = 0; i < a->w->ndocs; i++) {
        if (!ed_modified(&a->w->docs[i]->ed)) continue;
        if (doc_save(a, a->w->docs[i])) return -1;
        n++;
    }
    if (n) { hxu_invalidate(a->tree_body); hxu_invalidate(a->status); }
    return n;
}

void docs_free(app *a) {
    for (int i = 0; i < a->w->ndocs; i++) { ed_free(&a->w->docs[i]->ed); free(a->w->docs[i]->hl); free(a->w->docs[i]->rel); free(a->w->docs[i]->abs); free(a->w->docs[i]); }
    free(a->w->docs);
    a->w->docs = NULL; a->w->ndocs = 0; a->w->cur = NULL;
}

/* ---- colours ------------------------------------------------------------------------------- */

/* the highlighter's state at the start of line i, working down from what's known */
static int hl_state(doc *d, int i) {
    editor *e = &d->ed;
    if (e->dirty_from >= 0) {                          /* an edit: lines from there down are stale */
        if (d->hl_valid > e->dirty_from) d->hl_valid = e->dirty_from;
        e->dirty_from = -1;
    }
    if (d->hl_cap < e->n + 1) {
        d->hl_cap = (e->n + 1) * 2;
        d->hl = xrealloc(d->hl, sizeof *d->hl * (size_t)d->hl_cap);
    }
    if (d->hl_valid > e->n) d->hl_valid = e->n;
    if (d->hl_valid == 0) d->hl[0] = 0;
    unsigned char *k = NULL;
    int kcap = 0;
    while (d->hl_valid < i) {
        const eline *l = &e->l[d->hl_valid];
        if (l->n > kcap) { kcap = l->n * 2; k = xrealloc(k, (size_t)kcap); }
        d->hl[d->hl_valid + 1] = hl_line(d->lang, d->hl[d->hl_valid], l->s, l->n, k ? k : (unsigned char *)"");
        d->hl_valid++;
    }
    free(k);
    return d->hl[i];
}

/* ---- the view ---------------------------------------------------------------------------- */

#define BPW HXU_DP(18)      /* the breakpoint column, left of the line numbers */

static hxu_unit gutter_w(app *a) {
    int digits = 1;
    for (int n = a->w->cur ? a->w->cur->ed.n : 1; n >= 10; n /= 10) digits++;
    if (digits < 3) digits = 3;
    return BPW + digits * a->char_w + PAD;
}

static hxu_unit code_height(app *a) { return a->w->cur ? (a->w->cur->ed.n + 3) * a->row_h : 0; }

static hxu_unit text_x(app *a) { return gutter_w(a) + PAD - (a->w->cur ? a->w->cur->x : 0); }

/* the longest line, in columns (tabs expanded); worked out again after an edit */
static int widest(doc *d) {
    if (d->wide_ver != d->ed.version + 1) {
        int w = 0;
        for (int i = 0; i < d->ed.n; i++) { int v = ed_vis_col(&d->ed, i, d->ed.l[i].n); if (v > w) w = v; }
        d->wide = w;
        d->wide_ver = d->ed.version + 1;
    }
    return d->wide;
}

/* how wide the text is: room past the longest line for the caret to show with some after it */
static hxu_unit code_width(app *a) { return a->w->cur ? PAD + (widest(a->w->cur) + 8) * a->char_w + PAD * 3 : 0; }

static sbars code_bars(app *a) {
    doc *d = a->w->cur;
    if (!d || !d->ok) return (sbars){ .cursor = HXU_CURSOR_TEXT };
    return (sbars){ .y = &d->y, .h = code_height(a), .x = &d->x, .w = code_width(a), .x0 = gutter_w(a), .cursor = HXU_CURSOR_TEXT };
}

static void clamp_view(app *a) {
    doc *d = a->w->cur;
    if (!d) return;
    hxu_rect b = hxu_bounds(a->code_body);
    hxu_unit max = code_height(a) - b.h;
    if (d->y > max) d->y = max;
    if (d->y < 0) d->y = 0;
    hxu_unit xmax = code_width(a) - (b.w - gutter_w(a));
    if (d->x > xmax) d->x = xmax;
    if (d->x < 0) d->x = 0;
}

static void caret_visible(app *a) {
    doc *d = a->w->cur;
    if (!d) return;
    hxu_rect b = hxu_bounds(a->code_body);
    hxu_unit y = PAD / 2 + d->ed.cur.line * a->row_h;
    if (y < d->y) d->y = y;
    if (y + a->row_h * 2 > d->y + b.h) d->y = y + a->row_h * 2 - b.h;
    hxu_unit x = ed_vis_col(&d->ed, d->ed.cur.line, d->ed.cur.col) * a->char_w;
    hxu_unit room = b.w - gutter_w(a) - PAD * 3;
    if (x < d->x) d->x = x - a->char_w * 8 < 0 ? 0 : x - a->char_w * 8;
    if (x > d->x + room) d->x = x - room + a->char_w * 8;
    clamp_view(a);
}

void caret_kick(app *a) {
    a->caret_on = 1;
    a->blink_due = hxu_time_us(a->ui) + BLINK;
    hxu_wake_at(a->ui, a->blink_due);
}

void caret_wake(app *a, uint64_t now) {
    hxu_surface *f = hxu_focused(a->ui);
    if (now >= a->blink_due) {
        a->caret_on = !a->caret_on;
        a->blink_due = now + BLINK;
        if (f) hxu_invalidate(f);
    }
    if (f == a->code_body || f == a->find_box || f == a->repl_box || f == a->watch_box || f == a->dlg_input) hxu_wake_at(a->ui, a->blink_due);   /* no blinking unfocused */
}

void code_changed(app *a) {
    doc *d = a->w->cur;
    if (d && d->ok && d->ed.n != d->bp_n) {          /* lines came or went: the breakpoints below follow */
        int pivot = d->bp_caret < d->ed.cur.line ? d->bp_caret : d->ed.cur.line;
        dbg_bp_shift(&a->w->dbg, d->abs, pivot + 1, d->ed.n - d->bp_n);
        d->bp_n = d->ed.n;
    }
    if (d) d->bp_caret = d->ed.cur.line;
    caret_visible(a);
    caret_kick(a);
    hxu_invalidate(a->code_body);
    hxu_invalidate(a->status);
    if (a->tree_body) hxu_invalidate(a->tree_body);
    int was = a->w->title_unsaved;                       /* the title says when there's something unsaved */
    int now = a->w->cur && ed_modified(&a->w->cur->ed);
    if (now != was && a->w->cur) {
        char *t = xprintf("%s%s - %s - hxide", now ? "* " : "", a->w->cur->rel, a->w->proj.name);
        hxu_window_title(a->ui, t);
        free(t);
    }
    a->w->title_unsaved = now;
    if (a->tabs) hxu_invalidate(a->tabs);
}

void code_caret_xy(app *a, hxu_unit *x, hxu_unit *y) {
    hxu_rect r = hxu_layout_rect(a->code_body);
    doc *d = a->w->cur;
    *x = r.x + text_x(a) + (d ? ed_vis_col(&d->ed, d->ed.cur.line, d->ed.cur.col) * a->char_w : 0);
    *y = r.y + PAD / 2 + (d ? (d->ed.cur.line + 1) * a->row_h - d->y : 0);
}

void code_scroll_to_line(app *a, int line) {
    if (!a->w->cur) return;
    hxu_unit view = hxu_bounds(a->code_body).h;
    a->w->cur->y = (line - 1) * a->row_h - view / 3;    /* a third of the way down */
    a->w->cur->x = 0;
    clamp_view(a);
    hxu_invalidate(a->code_body);
}

static void code_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_BG);
    doc *d = a->w->cur;
    if (!d || !d->ok) {
        const char *msg = d && d->ed.binary ? "(a binary file)" : d ? "(can't read this file)" : "Pick a file on the left.";
        hxu_draw_text(c, a->sans, a->fs, PAD * 2, PAD * 2 + a->ascent, msg, -1, C_DIM);
        return;
    }
    editor *e = &d->ed;
    hxu_unit gw = gutter_w(a), tx = text_x(a), top = PAD / 2;
    int first = (d->y - top) / a->row_h;
    if (first < 0) first = 0;
    epos sf, st;
    ed_sel_range(e, &sf, &st);
    int focused = hxu_focused(a->ui) == s;
    const char *needle = a->find_open ? ed_text(&a->find.ed, NULL) : NULL;
    buf disp = { 0 };
    unsigned char *kinds = NULL, *dk = NULL;
    int kcap = 0;
    char num[16];
    for (int i = first; i < e->n; i++) {
        hxu_unit y = top + i * a->row_h - d->y;
        if (y > b.h) break;
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        const eline *l = &e->l[i];
        int exec = a->w->exec_path && a->w->exec_line == i + 1 && !strcmp(a->w->exec_path, d->abs);
        int frame = !exec && a->w->sel_path && a->w->sel_line == i + 1 && !strcmp(a->w->sel_path, d->abs);
        if (exec) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_EXEC);
        else if (frame) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_FRAME);
        else if (i + 1 == d->mark_line) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_MARK);
        else if (i == e->cur.line && !ed_has_sel(e)) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, 0xFF26282Bu);
        /* the selection on this line */
        if (ed_has_sel(e) && i >= sf.line && i <= st.line) {
            int v0 = i == sf.line ? ed_vis_col(e, i, sf.col) : 0;
            int v1 = i == st.line ? ed_vis_col(e, i, st.col) : ed_vis_col(e, i, l->n) + 1;   /* + the newline */
            hxu_fill(c, (hxu_rect){ tx + v0 * a->char_w, y, (v1 - v0) * a->char_w, a->row_h }, 0, C_SEL);
        }
        /* find matches */
        if (needle && *needle) {
            size_t nn = strlen(needle);
            for (int m = ed_find_at(e, i, 0, needle, a->find_flags); m >= 0; m = ed_find_at(e, i, m + 1, needle, a->find_flags)) {
                int v0 = ed_vis_col(e, i, m), v1 = ed_vis_col(e, i, m + (int)nn);
                hxu_stroke(c, (hxu_rect){ tx + v0 * a->char_w, y + HXU_DP(1), (v1 - v0) * a->char_w, a->row_h - HXU_DP(2) },
                           HXU_DP(2), HXU_DP(1), C_WARN);
            }
        }
        /* the text, a run of one colour at a time, tabs expanded */
        if (l->n > kcap) { kcap = l->n * 2; kinds = xrealloc(kinds, (size_t)kcap); }
        hl_line(d->lang, hl_state(d, i), l->s, l->n, kinds ? kinds : (unsigned char *)"");
        disp.n = 0;
        buf_add(&disp, "", 0);
        int dcap = l->n * e->tab + 1, v = 0;
        dk = xrealloc(dk, (size_t)dcap);
        int nd = 0;
        for (int j = 0; j < l->n; j++) {
            unsigned char ch = (unsigned char)l->s[j];
            if (ch == '\t') { int w = e->tab - v % e->tab; for (int t = 0; t < w; t++) { buf_add(&disp, " ", 1); dk[nd++] = kinds[j]; } v += w; continue; }
            buf_add(&disp, (const char *)&ch, 1);
            dk[nd++] = kinds[j];
            if ((ch & 0xC0) != 0x80) v++;
        }
        for (int j = 0, col = 0; j < nd;) {
            int z = j, cols = 0, blank = 1;
            while (z < nd && dk[z] == dk[j]) { if (((unsigned char)disp.s[z] & 0xC0) != 0x80) cols++; blank &= disp.s[z] == ' '; z++; }
            if (!blank)                                  /* only spaces: nothing to draw */
                hxu_draw_text(c, a->mono, a->fs, tx + col * a->char_w, base, disp.s + j, z - j, HL_COLOR[dk[j]]);
            col += cols;
            j = z;
        }
        /* what clangd says: a wavy line under it, a dot in the gutter */
        hxu_color dot = 0;
        for (int g = 0; g < d->ndiags; g++) {
            const ldiag *x = &d->diags[g];
            if (i < x->line || i > x->end_line) continue;
            hxu_color col = x->severity == 1 ? C_ERROR : x->severity == 2 ? C_WARN : C_DIM;
            if (!dot || x->severity == 1) dot = col;
            int c0 = i == x->line ? x->col : 0, c1 = i == x->end_line ? x->end_col : l->n;
            if (c0 > l->n) c0 = l->n;
            if (c1 > l->n) c1 = l->n;
            int v0 = ed_vis_col(e, i, c0), v1 = ed_vis_col(e, i, c1);
            if (v1 <= v0) v1 = v0 + 1;
            hxu_unit wy = y + a->row_h - HXU_DP(3), step = HXU_DP(3);
            for (hxu_unit wx = tx + v0 * a->char_w; wx < tx + v1 * a->char_w; wx += step)
                hxu_line(c, wx, wy + ((wx / step) & 1 ? HXU_DP(1.5) : 0), wx + step, wy + ((wx / step) & 1 ? 0 : HXU_DP(1.5)), HXU_DP(1), HXU_CAP_ROUND, col);
        }
        /* the caret */
        if (focused && a->caret_on && i == e->cur.line)
            hxu_fill(c, (hxu_rect){ tx + ed_vis_col(e, i, e->cur.col) * a->char_w - HXU_DP(1), y + HXU_DP(1), HXU_DP(2), a->row_h - HXU_DP(2) }, 0, 0xFFE0E0E0u);
        /* the gutter, over text scrolled under it */
        hxu_color gbg = exec ? C_EXEC : frame ? C_FRAME : i + 1 == d->mark_line ? C_MARK : C_BG;
        hxu_fill(c, (hxu_rect){ 0, y, gw, a->row_h }, 0, gbg);
        int n = snprintf(num, sizeof num, "%d", i + 1);
        hxu_draw_text(c, a->mono, a->fs, gw - PAD - n * a->char_w, base, num, n,
                      i == e->cur.line || i + 1 == d->mark_line ? C_TEXT : C_FAINT);
        int bp = dbg_bp_find(&a->w->dbg, d->abs, i + 1);
        hxu_unit cy = y + a->row_h / 2;
        if (bp >= 0) {                                   /* hollow until the debugger says it'll stop there */
            hxu_rect r = { HXU_DP(4), cy - HXU_DP(5), HXU_DP(10), HXU_DP(10) };
            if (a->w->dbg.r && !a->w->dbg.bps[bp].verified) hxu_stroke(c, r, HXU_DP(5), HXU_DP(1.5), C_BREAK);
            else hxu_fill_ellipse(c, r, C_BREAK);
        } else if (dot) hxu_fill_ellipse(c, (hxu_rect){ HXU_DP(6), cy - HXU_DP(2.5), HXU_DP(5), HXU_DP(5) }, dot);
        if (exec || frame) {                             /* an arrow: where it is */
            hxu_color ac = exec ? C_WARN : C_OK;
            hxu_unit ax = HXU_DP(3), aw = HXU_DP(12);
            hxu_line(c, ax, cy, ax + aw, cy, HXU_DP(2), HXU_CAP_ROUND, ac);
            hxu_line(c, ax + aw - HXU_DP(4), cy - HXU_DP(4), ax + aw, cy, HXU_DP(2), HXU_CAP_ROUND, ac);
            hxu_line(c, ax + aw - HXU_DP(4), cy + HXU_DP(4), ax + aw, cy, HXU_DP(2), HXU_CAP_ROUND, ac);
        }
    }
    free(kinds); free(dk);
    buf_free(&disp);
    free((char *)needle);
    hxu_fill(c, (hxu_rect){ gw - HXU_DP(1), 0, HXU_DP(1), b.h }, 0, C_LINE);
    sbars sb = code_bars(a);
    sbars_draw(a, s, c, &sb);
}

static epos pos_at(app *a, hxu_unit x, hxu_unit y) {
    doc *d = a->w->cur;
    int line = (y + d->y - PAD / 2) / a->row_h;
    if (y + d->y < PAD / 2) line = 0;
    if (line >= d->ed.n) return (epos){ d->ed.n - 1, d->ed.l[d->ed.n - 1].n };
    hxu_unit rx = x - text_x(a);
    int vis = rx < 0 ? 0 : (int)((rx + a->char_w / 2) / a->char_w);
    return (epos){ line, ed_col_at_vis(&d->ed, line, vis) };
}

/* ---- keys ------------------------------------------------------------------------------------ */

static void copy_out(app *a, int cut) {
    editor *e = &a->w->cur->ed;
    if (!ed_has_sel(e)) ed_select_line(e, e->cur.line);   /* nothing selected: the line */
    size_t n;
    char *t = ed_sel_text(e, &n);
    hxu_clipboard_set(a->ui, t, (int)n);
    free(t);
    if (cut) ed_backspace(e, 0);
    else ed_set_cursor(e, e->cur, 1);
}

static int edit_key(app *a, editor *e, const hxu_key *k, int single_line) {
    int ctrl = (k->mods & HXU_MOD_CTRL) != 0, shift = (k->mods & HXU_MOD_SHIFT) != 0;
    switch (k->key) {
    case HXU_KEY_LEFT:  ed_move(e, ctrl ? M_WORD_LEFT : M_LEFT, shift); return 1;
    case HXU_KEY_RIGHT: ed_move(e, ctrl ? M_WORD_RIGHT : M_RIGHT, shift); return 1;
    case HXU_KEY_HOME:  ed_move(e, ctrl ? M_DOC_START : M_HOME, shift); return 1;
    case HXU_KEY_END:   ed_move(e, ctrl ? M_DOC_END : M_END, shift); return 1;
    case HXU_KEY_BACKSPACE: ed_backspace(e, ctrl); return 1;
    case HXU_KEY_DELETE: ed_delete(e, ctrl); return 1;
    }
    if (!ctrl) return 0;
    switch (k->key) {
    case 'a': ed_select_all(e); return 1;
    case 'z': if (shift) ed_redo(e); else ed_undo(e); return 1;
    case 'y': ed_redo(e); return 1;
    case 'v': {
        size_t n;
        char *t = hxu_clipboard_get(a->ui, &n);
        if (t) {
            if (single_line) { for (size_t i = 0; i < n; i++) if (t[i] == '\n' || t[i] == '\r') { n = i; break; } }
            ed_paste(e, t, n);
            hxu_free(t);
        }
        return 1;
    }
    }
    return 0;
}

static int code_key(app *a, const hxu_key *k) {
    doc *d = a->w->cur;
    if (!d || !d->ok) return 0;
    editor *e = &d->ed;
    int ctrl = (k->mods & HXU_MOD_CTRL) != 0, shift = (k->mods & HXU_MOD_SHIFT) != 0;
    hxu_unit view = hxu_bounds(a->code_body).h;
    int page = view / a->row_h - 2;
    if (page < 1) page = 1;
    d->mark_line = 0;
    if (edit_key(a, e, k, 0)) return 1;
    switch (k->key) {
    case HXU_KEY_UP:
        if (ctrl) { d->y -= a->row_h; clamp_view(a); hxu_invalidate(a->code_body); return 2; }   /* scroll, the caret stays */
        ed_move(e, M_UP, shift); return 1;
    case HXU_KEY_DOWN:
        if (ctrl) { d->y += a->row_h; clamp_view(a); hxu_invalidate(a->code_body); return 2; }
        ed_move(e, M_DOWN, shift); return 1;
    case HXU_KEY_PAGE_UP: if (ctrl) return 0; ed_move_lines(e, -page, shift); d->y -= page * a->row_h; return 1;   /* Ctrl: tabs */
    case HXU_KEY_PAGE_DOWN: if (ctrl) return 0; ed_move_lines(e, page, shift); d->y += page * a->row_h; return 1;
    case HXU_KEY_ENTER: ed_newline(e); return 1;
    case HXU_KEY_TAB: if (ctrl) return 0; ed_tab(e, shift); return 1;
    }
    if (!ctrl) return 0;
    switch (k->key) {
    case HXU_KEY_SPACE: lang_complete(a, 1); return 2;
    case 'c': copy_out(a, 0); return 1;
    case 'x': copy_out(a, 1); return 1;
    case 's': doc_save_say(a, d); return 1;
    case '/': ed_toggle_comment(e, "// "); return 1;
    }
    return 0;
}

static int code_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    doc *d = a->w->cur;
    if (e->type == HXU_EV_POINTER_DOWN || e->type == HXU_EV_POINTER_MOVE || e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_LEAVE) {
        sbars sb = code_bars(a);
        int took = sbars_on(a, s, e, &sb);
        if (took == 2) { clamp_view(a); lang_comp_close(a); }
        if (took) return 1;
    }
    switch (e->type) {
    case HXU_EV_WHEEL: {
        if (!d) return 1;
        hxu_pointer *p = e->data;
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        d->y += (hxu_unit)((int64_t)dy * 3 * a->row_h / 120);
        d->x += (hxu_unit)((int64_t)dx * 6 * a->char_w / 120);
        clamp_view(a);
        lang_comp_close(a);
        hxu_invalidate(s);
        return 1;
    }
    case HXU_EV_ENTER: hxu_set_cursor(a->ui, HXU_CURSOR_TEXT); return 1;
    case HXU_EV_LEAVE: { hxu_pointer *p = e->data; if (!p->buttons) hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); return 1; }
    case HXU_EV_FOCUS: caret_kick(a); hxu_invalidate(s); return 1;
    case HXU_EV_BLUR: hxu_invalidate(s); return 1;
    case HXU_EV_RESIZE: clamp_view(a); return 0;
    case HXU_EV_POINTER_DOWN: {
        hxu_pointer *p = e->data;
        if (!d || !d->ok) return 1;
        if (p->button == HXU_BUTTON_RIGHT && p->x >= gutter_w(a)) {      /* the code's menu, for what's under it */
            epos at = pos_at(a, p->x, p->y), f, t;
            ed_sel_range(&d->ed, &f, &t);
            int in_sel = ed_has_sel(&d->ed) && (at.line > f.line || (at.line == f.line && at.col >= f.col)) &&
                         (at.line < t.line || (at.line == t.line && at.col <= t.col));
            if (!in_sel) ed_set_cursor(&d->ed, at, 0);
            lang_comp_close(a);
            code_changed(a);
            static const char *const ids[] = { "def", "decl", "refs", "rename", "-", "cut", "copy", "paste", "-", "search", "repl_proj", NULL };
            menu_popup_cmds(a, p->gx, p->gy, ids);
            return 1;
        }
        if (p->button != HXU_BUTTON_LEFT) return 1;
        epos at = pos_at(a, p->x, p->y);
        uint64_t now = hxu_time_us(a->ui);
        a->clicks = now - a->last_click < 400000 && at.line == a->click_line ? a->clicks % 3 + 1 : 1;
        a->last_click = now;
        a->click_line = at.line;
        d->mark_line = 0;
        lang_comp_close(a);
        if ((p->mods & HXU_MOD_CTRL) && p->x >= gutter_w(a)) {   /* Ctrl+click: go to its definition */
            ed_set_cursor(&d->ed, at, 0);
            code_changed(a);
            nav_goto_def(a);
            a->clicks = 0;
            return 1;
        }
        if (p->x < BPW) {                                                /* the breakpoint column */
            dbg_bp_toggle(&a->w->dbg, d->abs, at.line + 1);
            a->clicks = 0;
            hxu_invalidate(s);
            return 1;
        }
        if (p->x < gutter_w(a)) ed_select_line(&d->ed, at.line);          /* the gutter takes the line */
        else if (a->clicks == 2) ed_select_word(&d->ed, at);
        else if (a->clicks == 3) ed_select_line(&d->ed, at.line);
        else ed_set_cursor(&d->ed, at, (p->mods & HXU_MOD_SHIFT) != 0);
        code_changed(a);
        return 1;
    }
    case HXU_EV_POINTER_MOVE: {
        hxu_pointer *p = e->data;
        if (!d || !d->ok || !(p->buttons & 1) || a->clicks != 1) return 1;
        hxu_rect b = hxu_bounds(s);
        if (p->y < 0) d->y -= a->row_h;                 /* dragging past the edge scrolls */
        else if (p->y > b.h) d->y += a->row_h;
        clamp_view(a);
        ed_set_cursor(&d->ed, pos_at(a, p->x, p->y < 0 ? 0 : p->y > b.h ? b.h : p->y), 1);
        caret_kick(a);
        hxu_invalidate(s);
        return 1;
    }
    case HXU_EV_TEXT: {
        if (!d || !d->ok) return 0;
        hxu_text *t = e->data;
        d->mark_line = 0;
        ed_insert(&d->ed, t->utf8, strlen(t->utf8));
        code_changed(a);
        lang_edited(a, d);
        lang_typed(a, t->utf8);
        return 1;
    }
    case HXU_EV_KEY_DOWN: {
        if (lang_comp_key(a, e->data)) return 1;   /* the completion list has the arrows and Enter */
        uint64_t v = d ? d->ed.version : 0;
        int r = code_key(a, e->data);
        if (r == 1) {
            code_changed(a);
            if (d && d->ed.version != v) lang_edited(a, d);
            lang_after_key(a, e->data);
        }
        return r != 0;
    }
    }
    return 0;
}

/* ---- a one-line text field ------------------------------------------------------------------- */

static void field_draw(hxu_surface *s, hxu_canvas *c) {
    field *f = hxu_user(s);
    app *a = f->a;
    hxu_rect b = hxu_bounds(s);
    int focused = hxu_focused(a->ui) == s;
    hxu_fill(c, b, HXU_DP(4), C_BG);
    hxu_stroke(c, b, HXU_DP(4), HXU_DP(1), focused ? C_ACCENT : C_LINE);
    editor *e = &f->ed;
    const eline *l = &e->l[0];
    hxu_unit x0 = HXU_DP(6) - f->x, base = (b.h + a->ascent) / 2 - HXU_DP(1);
    if (ed_has_sel(e)) {
        epos p, q;
        ed_sel_range(e, &p, &q);
        hxu_fill(c, (hxu_rect){ x0 + ed_vis_col(e, 0, p.col) * a->char_w, HXU_DP(4), (ed_vis_col(e, 0, q.col) - ed_vis_col(e, 0, p.col)) * a->char_w, b.h - HXU_DP(8) }, 0, C_SEL);
    }
    if (l->n) hxu_draw_text(c, a->mono, a->fs, x0, base, l->s, l->n, C_TEXT);
    else if (f->hint) hxu_draw_text(c, a->sans, a->fs, HXU_DP(6), base, f->hint, -1, C_FAINT);
    if (focused && a->caret_on)
        hxu_fill(c, (hxu_rect){ x0 + ed_vis_col(e, 0, e->cur.col) * a->char_w - HXU_DP(1), HXU_DP(5), HXU_DP(2), b.h - HXU_DP(10) }, 0, 0xFFE0E0E0u);
}

static void field_scroll(field *f, hxu_surface *s) {
    hxu_unit w = hxu_bounds(s).w - HXU_DP(12), x = ed_vis_col(&f->ed, 0, f->ed.cur.col) * f->a->char_w;
    if (x < f->x) f->x = x;
    if (x > f->x + w) f->x = x - w;
}

static int field_on(hxu_surface *s, hxu_event *e) {
    field *f = hxu_user(s);
    app *a = f->a;
    if (e->phase != HXU_PHASE_TARGET) return 0;
    uint64_t before = f->ed.version;
    switch (e->type) {
    case HXU_EV_ENTER: hxu_set_cursor(a->ui, HXU_CURSOR_TEXT); return 1;
    case HXU_EV_LEAVE: hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); return 1;
    case HXU_EV_FOCUS: caret_kick(a); hxu_invalidate(s); return 1;
    case HXU_EV_BLUR: hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: case HXU_EV_POINTER_MOVE: {
        hxu_pointer *p = e->data;
        if (e->type == HXU_EV_POINTER_MOVE && !(p->buttons & 1)) return 1;
        hxu_unit rx = p->x - HXU_DP(6) + f->x;
        int vis = rx < 0 ? 0 : (int)((rx + a->char_w / 2) / a->char_w);
        ed_set_cursor(&f->ed, (epos){ 0, ed_col_at_vis(&f->ed, 0, vis) }, e->type == HXU_EV_POINTER_MOVE || (p->mods & HXU_MOD_SHIFT));
        break;
    }
    case HXU_EV_TEXT: { hxu_text *t = e->data; ed_insert(&f->ed, t->utf8, strlen(t->utf8)); break; }
    case HXU_EV_KEY_DOWN: {
        hxu_key *k = e->data;
        if (f->key && f->key(a, f, k)) { hxu_invalidate(s); return 1; }
        int ctrl = (k->mods & HXU_MOD_CTRL) != 0;
        if (ctrl && (k->key == 'c' || k->key == 'x') && ed_has_sel(&f->ed)) {
            size_t n;
            char *t = ed_sel_text(&f->ed, &n);
            hxu_clipboard_set(a->ui, t, (int)n);
            free(t);
            if (k->key == 'x') ed_backspace(&f->ed, 0);
            break;
        }
        if (!edit_key(a, &f->ed, k, 1)) return 0;
        break;
    }
    default: return 0;
    }
    field_scroll(f, s);
    caret_kick(a);
    hxu_invalidate(s);
    if (f->ed.version != before && f->changed) f->changed(a, f);
    return 1;
}

/* ---- the find bar ---------------------------------------------------------------------------- */

static int count_matches(app *a, const char *needle, int *which) {
    editor *e = &a->w->cur->ed;
    epos f, t;
    ed_sel_range(e, &f, &t);
    int n = 0;
    *which = 0;
    for (int i = 0; i < e->n && n < 100000; i++)
        for (int m = ed_find_at(e, i, 0, needle, a->find_flags); m >= 0; m = ed_find_at(e, i, m + 1, needle, a->find_flags)) {
            n++;
            if (i == f.line && m == f.col) *which = n;
        }
    return n;
}

static void bar_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    char *needle = ed_text(&a->find.ed, NULL);
    char info[96] = "";
    if (*needle && a->repl_project) {                  /* what Find in Project found */
        if (!a->proj_hits) snprintf(info, sizeof info, "no matches");
        else snprintf(info, sizeof info, "%d match%s in %d file%s", a->proj_hits, a->proj_hits == 1 ? "" : "es",
                      a->proj_files, a->proj_files == 1 ? "" : "s");
    } else if (*needle && a->w->cur && a->w->cur->ok) {
        int which, n = count_matches(a, needle, &which);
        if (!n) snprintf(info, sizeof info, "no matches");
        else if (which) snprintf(info, sizeof info, "%d of %d", which, n);
        else snprintf(info, sizeof info, "%d match%s", n, n == 1 ? "" : "es");
    }
    free(needle);
    hxu_unit base = BAR_H / 2 + a->ascent / 2 - HXU_DP(1);
    hxu_unit x = HXU_DP(8) + HXU_DP(260) + HXU_DP(8);
    const char *opts[2] = { "Aa", "W" };
    int bits[2] = { FIND_CASE, FIND_WORD };
    for (int i = 0; i < 2; i++) {                      /* the toggles: Alt+C, Alt+W */
        hxu_rect r = { x, HXU_DP(6), HXU_DP(28), BAR_H - HXU_DP(12) };
        if (a->find_flags & bits[i]) hxu_fill(c, r, HXU_DP(4), C_SEL);
        hxu_unit w = text_width(a->sans, a->fs, opts[i]);
        hxu_draw_text(c, a->sans, a->fs, x + (r.w - w) / 2, base, opts[i], -1, a->find_flags & bits[i] ? C_TEXT : C_DIM);
        x += HXU_DP(32);
    }
    char scope[96];                                    /* where Ctrl+Shift+F and H go: Alt+S, or a click */
    snprintf(scope, sizeof scope, "in %s", scope_name(a));
    hxu_unit sw = text_width(a->sans, HXU_DP(12), scope) + HXU_DP(16);
    hxu_rect sr = { x, HXU_DP(6), sw, BAR_H - HXU_DP(12) };
    hxu_fill(c, sr, HXU_DP(4), a->repl_project ? C_SEL : C_HOVER);
    hxu_draw_text(c, a->sans, HXU_DP(12), x + HXU_DP(8), base, scope, -1, a->repl_project ? C_TEXT : C_DIM);
    x += sw + HXU_DP(4);
    hxu_draw_text(c, a->sans, a->fs, x + HXU_DP(6), base, info, -1, !strcmp(info, "no matches") ? C_ERROR : C_DIM);
    if (a->repl_open) {
        hxu_unit y2 = BAR_H + BAR_H / 2 + a->ascent / 2 - HXU_DP(1);
        hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(276), y2, a->repl_project
            ? "Enter: replace in every file listed below    Alt+S: where    (Edit > Undo Replace in Project)"
            : "Enter: replace    Ctrl+Enter: all    Ctrl+Shift+H: in the project", -1, C_FAINT);
    }
}

static void find_again(app *a, int back) {
    if (!a->w->cur || !a->w->cur->ok) return;
    char *needle = ed_text(&a->find.ed, NULL);
    if (*needle) {
        if (ed_find(&a->w->cur->ed, needle, a->find_flags | (back ? FIND_BACK : 0))) app_status(a, DIAG_WARNING, "not found: %s", needle);
        a->w->cur->mark_line = 0;
        code_changed(a);
    }
    free(needle);
    hxu_invalidate(a->find_bar);
}

static void find_changed(app *a, field *f) {          /* as you type: from where the search began */
    (void)f;
    if (!a->w->cur || !a->w->cur->ok) return;
    ed_set_cursor(&a->w->cur->ed, a->find_from, 0);
    char *needle = ed_text(&a->find.ed, NULL);
    if (*needle) ed_find(&a->w->cur->ed, needle, a->find_flags);
    free(needle);
    code_changed(a);
    hxu_invalidate(a->find_bar);
}

static void next_scope(app *a) {
    a->find_scope = (a->find_scope + 1) % 3;
    if (a->find_scope == SCOPE_TARGET && !a->w->proj.targets.n) a->find_scope = SCOPE_OPEN;   /* no targets: the project is the one */
    hxu_invalidate(a->find_bar);
    if (a->repl_project) project_search(a);            /* what would change, again */
    else app_status(a, DIAG_NONE, "Find in Project (Ctrl+Shift+F) looks in %s", scope_name(a));
}

static int find_toggles(app *a, const hxu_key *k) {
    if (!(k->mods & HXU_MOD_ALT) || (k->key != 'c' && k->key != 'w' && k->key != 's')) return 0;
    if (k->key == 's') { next_scope(a); return 1; }
    a->find_flags ^= k->key == 'c' ? FIND_CASE : FIND_WORD;
    find_changed(a, &a->find);
    if (a->repl_project) project_search(a);
    return 1;
}

static int bar_on(hxu_surface *s, hxu_event *e) {       /* clicks on the toggles and the scope */
    app *a = hxu_user(s);
    if (e->type != HXU_EV_POINTER_DOWN) return 0;
    hxu_pointer *p = e->data;
    hxu_unit x = HXU_DP(8) + HXU_DP(260) + HXU_DP(8);
    if (p->y > BAR_H) return 0;
    if (p->x >= x && p->x < x + HXU_DP(64)) {
        a->find_flags ^= p->x < x + HXU_DP(32) ? FIND_CASE : FIND_WORD;
        find_changed(a, &a->find);
        if (a->repl_project) project_search(a);
        return 1;
    }
    char scope[96];
    snprintf(scope, sizeof scope, "in %s", scope_name(a));
    x += HXU_DP(64);
    if (p->x >= x && p->x < x + text_width(a->sans, HXU_DP(12), scope) + HXU_DP(16)) { next_scope(a); return 1; }
    return 0;
}

static int find_key(app *a, field *f, const hxu_key *k) {
    (void)f;
    if (k->key == HXU_KEY_ENTER && a->repl_project) { project_search(a); return 1; }   /* list what would change */
    if (k->key == HXU_KEY_ENTER) { find_again(a, (k->mods & HXU_MOD_SHIFT) != 0); return 1; }
    if (k->key == HXU_KEY_ESCAPE) { find_hide(a); return 1; }
    if (k->key == HXU_KEY_TAB && a->repl_open) { hxu_focus(a->repl_box); return 1; }
    if (k->key == HXU_KEY_DOWN) { find_again(a, 0); return 1; }
    if (k->key == HXU_KEY_UP) { find_again(a, 1); return 1; }
    return find_toggles(a, k);
}

static int repl_key(app *a, field *f, const hxu_key *k) {
    (void)f;
    if (k->key == HXU_KEY_ESCAPE) { find_hide(a); return 1; }
    if (k->key == HXU_KEY_TAB) { hxu_focus(a->find_box); return 1; }
    if (k->key != HXU_KEY_ENTER) return find_toggles(a, k);
    char *needle = ed_text(&a->find.ed, NULL), *with = ed_text(&a->repl.ed, NULL);
    if (a->repl_project) {
        replace_in_project(a, needle, with, a->find_flags);
        free(needle); free(with);
        hxu_invalidate(a->find_bar);
        return 1;
    }
    if (!a->w->cur || !a->w->cur->ok) { free(needle); free(with); return 1; }
    if (*needle) {
        if (k->mods & HXU_MOD_CTRL) {
            int n = ed_replace_all(&a->w->cur->ed, needle, with, a->find_flags);
            app_status(a, n ? DIAG_OK : DIAG_WARNING, "replaced %d", n);
        } else ed_replace(&a->w->cur->ed, needle, with, a->find_flags);
        code_changed(a);
    }
    free(needle); free(with);
    hxu_invalidate(a->find_bar);
    return 1;
}

static void place_bar(app *a) {
    hxu_unit h = !a->find_open ? 0 : a->repl_open ? BAR_H * 2 : BAR_H;
    hxu_set_flags(a->find_bar, a->find_open ? 0 : HXU_HIDDEN, a->find_open ? HXU_HIDDEN : 0);
    hxu_set_anchor(a->find_bar, (hxu_anchor){ 0, 0, 65536, 0 }, 0, TABS_H, 0, TABS_H + h);
    hxu_set_anchor(a->code_body, HXU_STRETCH, 0, TABS_H + h, 0, 0);
    hxu_set_flags(a->repl_box, a->repl_open ? 0 : HXU_HIDDEN, a->repl_open ? HXU_HIDDEN : 0);
}

void find_show(app *a, int replace) {
    int was = a->find_open;
    a->repl_project = 0;
    a->find_open = 1;
    a->repl_open = replace || (was && a->repl_open);
    if (a->w->cur && a->w->cur->ok) {
        editor *e = &a->w->cur->ed;
        epos f, t;
        ed_sel_range(e, &f, &t);
        a->find_from = f;
        if (ed_has_sel(e) && f.line == t.line) {      /* the selection is what to look for */
            size_t n;
            char *s = ed_sel_text(e, &n);
            ed_set_text(&a->find.ed, s, n);
            free(s);
        }
        ed_select_all(&a->find.ed);
    }
    place_bar(a);
    hxu_focus(replace ? (a->find.ed.l[0].n ? a->repl_box : a->find_box) : a->find_box);
    caret_kick(a);
    hxu_invalidate(a->find_bar);
    hxu_invalidate(a->code_body);
}

void find_show_project(app *a) {
    find_show(a, 1);
    a->repl_project = 1;
    char *needle = ed_text(&a->find.ed, NULL);
    if (*needle) project_search(a);                    /* what would change */
    else hxu_focus(a->find_box);
    free(needle);
    hxu_invalidate(a->find_bar);
}

void find_hide(app *a) {
    a->find_open = a->repl_open = a->repl_project = 0;
    place_bar(a);
    hxu_focus(a->code_body);
    hxu_invalidate(a->code_body);
}

/* ---- searching the project ---------------------------------------------------------------------- */

static void search_doc(app *a, const editor *e, const char *rel, const char *needle, int *hits, int *files) {
    int found = 0;
    for (int i = 0; i < e->n && *hits < 5000; i++) {
        int m = ed_find_at(e, i, 0, needle, a->find_flags);
        if (m < 0) continue;
        const char *s = e->l[i].s;
        while (*s == ' ' || *s == '\t') s++;
        char *line = xprintf("%s:%d:%d: %.200s", rel, i + 1, m + 1, s);
        out_add_at(a, line, DIAG_MATCH, rel, i + 1, m + 1);
        free(line);
        (*hits)++;
        found = 1;
    }
    *files += found;
}

static void search_files(app *a, const strv *files, const char *needle, int *hits, int *files_hit) {
    for (int i = 0; i < files->n && *hits < 5000; i++) {
        const char *rel = files->v[i];
        doc *d = doc_find(a, rel);                     /* an open file: what's being edited, saved or not */
        if (d) { if (d->ok) search_doc(a, &d->ed, rel, needle, hits, files_hit); continue; }
        char *path = rel[0] == '/' ? xstrdup(rel) : xprintf("%s/%s", a->w->proj.root, rel);
        editor e;
        ed_init(&e);
        if (!ed_load(&e, path) && !e.binary && e.n < 200000) search_doc(a, &e, rel, needle, hits, files_hit);
        ed_free(&e);
        free(path);
    }
}

void project_search(app *a) {
    if (a->w->running) { app_status(a, DIAG_WARNING, "%s is still running", a->w->running); return; }
    char *needle = ed_text(&a->find.ed, NULL);
    if (a->w->cur && a->w->cur->ok && (!a->find_open || !*needle)) {   /* the selection, or the word at the caret */
        editor *e = &a->w->cur->ed;
        if (!ed_has_sel(e)) ed_select_word(e, e->cur);
        size_t n;
        free(needle);
        needle = ed_sel_text(e, &n);
        if (strchr(needle, '\n')) *strchr(needle, '\n') = 0;
        ed_set_text(&a->find.ed, needle, strlen(needle));
    }
    if (!*needle) { free(needle); find_show(a, 0); app_status(a, DIAG_NONE, "type what to find, then Ctrl+Shift+F"); return; }
    out_clear(a);
    char *head = xprintf("$ search %s%s\"%s\" in %s", a->find_flags & FIND_CASE ? "(case) " : "",
                         a->find_flags & FIND_WORD ? "(word) " : "", needle, scope_name(a));
    out_add(a, head);
    free(head);
    int hits = 0, files = 0;
    strv list = { 0 };
    scope_files(a, a->find_scope, 0, &list);
    search_files(a, &list, needle, &hits, &files);
    sv_free(&list);
    a->proj_hits = hits;
    a->proj_files = files;
    hxu_invalidate(a->find_bar);
    app_status(a, hits ? DIAG_OK : DIAG_WARNING, "%d match%s in %d file%s for \"%s\"%s%s", hits, hits == 1 ? "" : "es",
               files, files == 1 ? "" : "s", needle, hits >= 5000 ? " (the first 5000)" : "",
               a->repl_project && hits ? ": Enter in the second box replaces them" : "");
    a->w->out_scroll = 0;
    a->w->out_follow = 0;
    hxu_invalidate(a->out_body);
    free(needle);
}

/* ---- building it ---------------------------------------------------------------------------- */

hxu_surface *field_new(app *a, field *f, hxu_surface *parent, const char *name, hxu_unit top, const char *hint,
                              void (*changed)(app *, field *), int (*key)(app *, field *, const hxu_key *)) {
    f->a = a; f->hint = hint; f->changed = changed; f->key = key;
    ed_init(&f->ed);
    return hxu_surface_new(parent, &(hxu_surface_desc){ .name = name, .anchor = HXU_PIN(0, 0),
        .l = HXU_DP(8), .t = top + HXU_DP(5), .r = HXU_DP(8) + HXU_DP(260), .b = top + BAR_H - HXU_DP(5),
        .flags = HXU_FOCUSABLE | HXU_CLIP, .draw = field_draw, .on = field_on, .user = f });
}

void code_build(app *a, hxu_surface *pane) {
    a->code_body = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "code", .anchor = HXU_STRETCH,
        .draw = code_draw, .on = code_on, .user = a, .flags = HXU_FOCUSABLE });
    a->find_bar = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "find", .anchor = { 0, 0, 65536, 0 },
        .b = BAR_H, .flags = HXU_HIDDEN, .draw = bar_draw, .on = bar_on, .user = a });
    a->find_box = field_new(a, &a->find, a->find_bar, "what", 0, "Find (Enter, Shift+Enter; Alt+C case, Alt+W word, Alt+S where)", find_changed, find_key);
    a->repl_box = field_new(a, &a->repl, a->find_bar, "with", BAR_H, "Replace with", NULL, repl_key);
    tabs_build(a, pane);
    place_bar(a);
    lang_build_popup(a);
}
