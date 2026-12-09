/* tabs.c -- a tab for each open file, above the code view.
 *
 * The tabs are the open files in the order they were opened (drag one to move
 * it). Closing the shown one goes back to the one used before it, which is why
 * each file also remembers when it was last shown. A tab shows the file's name
 * (and its folder too, when two open files share a name), a dot while it's
 * unsaved, an x to close it on hover, and a yellow arrow where the debugger
 * is stopped. Middle-click closes; right-click has the rest.
 */
#define _XOPEN_SOURCE 700
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAB_PAD   HXU_DP(12)
#define CLOSE_W   HXU_DP(20)
#define TAB_MIN   HXU_DP(72)
#define TAB_MAX   HXU_DP(260)

/* ---- what a tab says and where it is ------------------------------------------------------ */

static const char *base_of(const char *rel) { const char *s = strrchr(rel, '/'); return s ? s + 1 : rel; }

static int same_name(app *a, int i) {               /* another open file is called the same */
    for (int j = 0; j < a->w->ndocs; j++)
        if (j != i && !strcmp(base_of(a->w->docs[j]->rel), base_of(a->w->docs[i]->rel))) return 1;
    return 0;
}

/* the folder shown after the name: the last one or two parts of it */
static void folder_of(const char *rel, char *out, size_t n) {
    const char *slash = strrchr(rel, '/');
    if (!slash) { snprintf(out, n, "./"); return; }
    const char *start = slash;
    int parts = 0;
    while (start > rel && parts < 2) { start--; if (*start == '/') parts++; }
    if (*start == '/') start++;
    snprintf(out, n, "%.*s", (int)(slash - start), start);
}

static hxu_unit tab_w(app *a, int i) {
    hxu_unit w = TAB_PAD + text_width(a->sans, a->fs, base_of(a->w->docs[i]->rel)) + HXU_DP(6) + CLOSE_W + HXU_DP(6);
    if (same_name(a, i)) {
        char f[256];
        folder_of(a->w->docs[i]->rel, f, sizeof f);
        w += text_width(a->sans, HXU_DP(11), f) + HXU_DP(8);
    }
    if (a->w->exec_path && a->w->docs[i]->abs && !strcmp(a->w->exec_path, a->w->docs[i]->abs)) w += HXU_DP(14);
    return w < TAB_MIN ? TAB_MIN : w > TAB_MAX ? TAB_MAX : w;
}

static hxu_unit tab_x(app *a, int i) {               /* before scrolling */
    hxu_unit x = 0;
    for (int j = 0; j < i; j++) x += tab_w(a, j);
    return x;
}

static int tab_at(app *a, hxu_unit x) {
    hxu_unit at = x + a->w->tab_scroll, t = 0;
    for (int i = 0; i < a->w->ndocs; i++) {
        hxu_unit w = tab_w(a, i);
        if (at >= t && at < t + w) return i;
        t += w;
    }
    return -1;
}

static int on_close(app *a, int i, hxu_unit x) {
    hxu_unit r = tab_x(a, i) - a->w->tab_scroll + tab_w(a, i);
    return x >= r - CLOSE_W - HXU_DP(6) && x < r - HXU_DP(4);
}

static void clamp(app *a) {
    hxu_unit view = a->tabs ? hxu_bounds(a->tabs).w : 0, all = tab_x(a, a->w->ndocs);
    if (a->w->tab_scroll > all - view) a->w->tab_scroll = all - view;
    if (a->w->tab_scroll < 0) a->w->tab_scroll = 0;
}

void tabs_reveal(app *a) {                           /* the shown file's tab in view */
    if (!a->tabs) return;
    for (int i = 0; i < a->w->ndocs; i++) {
        if (a->w->docs[i] != a->w->cur) continue;
        hxu_unit x = tab_x(a, i), w = tab_w(a, i), view = hxu_bounds(a->tabs).w;
        if (x < a->w->tab_scroll) a->w->tab_scroll = x;
        if (x + w > a->w->tab_scroll + view) a->w->tab_scroll = x + w - view;
    }
    clamp(a);
    hxu_invalidate(a->tabs);
}

/* ---- drawing ------------------------------------------------------------------------------- */

static void x_mark(hxu_canvas *c, hxu_unit cx, hxu_unit cy, hxu_color col) {
    hxu_unit d = HXU_DP(3.5);
    hxu_line(c, cx - d, cy - d, cx + d, cy + d, HXU_DP(1.4), HXU_CAP_ROUND, col);
    hxu_line(c, cx - d, cy + d, cx + d, cy - d, HXU_DP(1.4), HXU_CAP_ROUND, col);
}

static void tabs_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit x = -a->w->tab_scroll;
    for (int i = 0; i < a->w->ndocs; i++) {
        doc *d = a->w->docs[i];
        hxu_unit w = tab_w(a, i);
        if (x + w < 0) { x += w; continue; }
        if (x > b.w) break;
        int cur = d == a->w->cur, hov = i == a->tab_hover;
        hxu_rect r = { x, 0, w, b.h - (cur ? 0 : HXU_DP(1)) };
        hxu_fill(c, r, 0, cur ? C_BG : hov ? C_HOVER : C_PANEL);
        if (cur) hxu_fill(c, (hxu_rect){ x, 0, w, HXU_DP(2) }, 0, C_ACCENT);
        hxu_fill(c, (hxu_rect){ x + w - HXU_DP(1), HXU_DP(6), HXU_DP(1), b.h - HXU_DP(12) }, 0, C_LINE);
        hxu_unit base = (b.h + a->ascent) / 2 - HXU_DP(1), tx = x + TAB_PAD;
        if (a->w->exec_path && d->abs && !strcmp(a->w->exec_path, d->abs)) {   /* the debugger is stopped in it */
            hxu_unit cy = b.h / 2;
            hxu_line(c, tx, cy, tx + HXU_DP(8), cy, HXU_DP(2), HXU_CAP_ROUND, C_WARN);
            hxu_line(c, tx + HXU_DP(4), cy - HXU_DP(4), tx + HXU_DP(8), cy, HXU_DP(2), HXU_CAP_ROUND, C_WARN);
            hxu_line(c, tx + HXU_DP(4), cy + HXU_DP(4), tx + HXU_DP(8), cy, HXU_DP(2), HXU_CAP_ROUND, C_WARN);
            tx += HXU_DP(14);
        }
        hxu_unit nw = hxu_draw_text(c, a->sans, a->fs, tx, base, base_of(d->rel), -1, cur ? C_TEXT : C_DIM);
        if (same_name(a, i)) {
            char f[256];
            folder_of(d->rel, f, sizeof f);
            hxu_draw_text(c, a->sans, HXU_DP(11), tx + nw + HXU_DP(8), base, f, -1, C_FAINT);
        }
        hxu_unit cx = x + w - HXU_DP(6) - CLOSE_W / 2, cy = b.h / 2;
        int modified = d->ok && ed_modified(&d->ed);
        if (hov && a->tab_hover_close) hxu_fill(c, (hxu_rect){ cx - HXU_DP(9), cy - HXU_DP(9), HXU_DP(18), HXU_DP(18) }, HXU_DP(4), 0xFF45484Du);
        if (hov || (cur && !modified)) x_mark(c, cx, cy, hov && a->tab_hover_close ? C_TEXT : C_DIM);
        else if (modified) hxu_fill_ellipse(c, (hxu_rect){ cx - HXU_DP(4), cy - HXU_DP(4), HXU_DP(8), HXU_DP(8) }, C_WARN);
        x += w;
    }
}

/* ---- closing more than one ----------------------------------------------------------------- */

/* Close every tab but `keep` (NULL: all). Unsaved ones stay open: they're said. */
static void close_all_but(app *a, doc *keep) {
    int stayed = 0;
    for (int i = a->w->ndocs - 1; i >= 0; i--) {
        doc *d = a->w->docs[i];
        if (d == keep) continue;
        if (d->ok && ed_modified(&d->ed)) { stayed++; continue; }
        doc_close(a, d);
    }
    if (stayed) app_status(a, DIAG_WARNING, "%d unsaved file%s stayed open", stayed, stayed == 1 ? "" : "s");
    tabs_reveal(a);
}

static void m_close(app *a, void *arg) { doc_close(a, arg); tabs_reveal(a); }
static void m_close_others(app *a, void *arg) { close_all_but(a, arg); }
static void m_close_all(app *a, void *arg) { (void)arg; close_all_but(a, NULL); }
void tabs_close_all(app *a) { close_all_but(a, NULL); }
static void m_copy_path(app *a, void *arg) {
    doc *d = arg;
    hxu_clipboard_set(a->ui, d->abs, (int)strlen(d->abs));
    app_status(a, DIAG_NONE, "copied %s", d->abs);
}
static void m_copy_rel(app *a, void *arg) {
    doc *d = arg;
    hxu_clipboard_set(a->ui, d->rel, (int)strlen(d->rel));
    app_status(a, DIAG_NONE, "copied %s", d->rel);
}

/* ---- input --------------------------------------------------------------------------------- */

static int tabs_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL:
        a->w->tab_scroll += (hxu_unit)((int64_t)(p->wheel_y ? p->wheel_y : p->wheel_x) * HXU_DP(60) / 120);
        clamp(a);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_MOVE: {
        if ((p->buttons & 1) && a->tab_drag >= 0) {    /* dragging a tab along */
            int j = tab_at(a, p->x);
            if (p->x < 0) j = 0;
            if (j < 0) j = a->w->ndocs - 1;
            if (j != a->tab_drag && j >= 0) {
                doc *d = a->w->docs[a->tab_drag];
                if (j > a->tab_drag) memmove(a->w->docs + a->tab_drag, a->w->docs + a->tab_drag + 1, sizeof *a->w->docs * (size_t)(j - a->tab_drag));
                else memmove(a->w->docs + j + 1, a->w->docs + j, sizeof *a->w->docs * (size_t)(a->tab_drag - j));
                a->w->docs[j] = d;
                a->tab_drag = j;
                a->tab_hover = j;
                hxu_invalidate(s);
            }
            return 1;
        }
        int h = tab_at(a, p->x), hc = h >= 0 && on_close(a, h, p->x);
        if (h != a->tab_hover || hc != a->tab_hover_close) {
            a->tab_hover = h;
            a->tab_hover_close = hc;
            hxu_invalidate(s);
            if (h >= 0) app_status(a, DIAG_NONE, "%s", a->w->docs[h]->abs ? a->w->docs[h]->abs : a->w->docs[h]->rel);
        }
        return 1;
    }
    case HXU_EV_LEAVE: a->tab_hover = -1; a->tab_hover_close = 0; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = tab_at(a, p->x);
        a->tab_drag = -1;
        if (i < 0) return 1;
        doc *d = a->w->docs[i];
        if (p->button == HXU_BUTTON_MIDDLE || (p->button == HXU_BUTTON_LEFT && on_close(a, i, p->x))) {
            doc_close(a, d);
            a->tab_hover = -1;
            tabs_reveal(a);
            return 1;
        }
        if (p->button == HXU_BUTTON_RIGHT) {
            mitem m[] = {
                { "Close", "Ctrl+W", -1, 1, 0, m_close, d },
                { "Close Others", NULL, -1, a->w->ndocs > 1, 0, m_close_others, d },
                { "Close All", NULL, -1, 1, 0, m_close_all, NULL },
                { NULL, NULL, -1, 0, 1, NULL, NULL },
                { "Copy Path", NULL, -1, d->abs != NULL, 0, m_copy_path, d },
                { "Copy Relative Path", NULL, -1, 1, 0, m_copy_rel, d },
            };
            menu_popup(a, p->gx, p->gy, m, (int)(sizeof m / sizeof m[0]));
            return 1;
        }
        if (p->button == HXU_BUTTON_LEFT) {
            a->tab_drag = i;
            if (d != a->w->cur) app_open(a, d->rel, 0);
            else hxu_focus(a->code_body);
        }
        return 1;
    }
    case HXU_EV_POINTER_UP: a->tab_drag = -1; return 1;
    case HXU_EV_RESIZE: clamp(a); return 0;
    }
    return 0;
}

void tabs_step(app *a, int dir) {                    /* Ctrl+Tab, Ctrl+Shift+Tab */
    if (a->w->ndocs < 2) return;
    int at = 0;
    while (at < a->w->ndocs && a->w->docs[at] != a->w->cur) at++;
    at = (at + dir + a->w->ndocs) % a->w->ndocs;
    app_open(a, a->w->docs[at]->rel, 0);
}

void tabs_build(app *a, hxu_surface *pane) {
    a->tab_hover = a->tab_drag = -1;
    a->tabs = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "tabs", .anchor = { 0, 0, 65536, 0 },
        .b = TABS_H, .draw = tabs_draw, .on = tabs_on, .user = a });
}
