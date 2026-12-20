/* projects.c -- more than one project in the window, a tab for each.
 *
 * Each project (ws) has its own files, build, clangd and debugger, and they
 * all keep going while it's in a background tab: debug a server in one tab
 * and its client in another. Keys and the toolbar act on the tab shown.
 *
 * A background project's threads post to the UI thread with the project, and
 * what they say is handled with it as the working project (ws_enter), which
 * includes being in its folder, since paths like build/clangd.log are
 * relative. It's all on the one thread, so nothing is drawn in between.
 *
 * A project's tab has a dot: green while its program runs, yellow while it's
 * stopped (brighter until you've looked, after stopping in the background),
 * grey once it has exited, blue while it builds. .hxide/lock is held while a
 * project is open, so a second window on the same one warns: they'd share
 * build/, dist/ and .hxide/session.
 */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ui.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define PTAB_MIN HXU_DP(90)
#define PTAB_MAX HXU_DP(240)
#define CLOSE_W  HXU_DP(20)

/* ---- the working project -------------------------------------------------------------------- */

ws *ws_enter(app *a, ws *w) {
    ws *was = a->w;
    a->w = w;
    if (w && chdir(w->proj.root)) { /* its paths are relative to its folder: always, as the folder may be another's */ }
    return was;
}

void ws_leave(app *a, ws *was) {
    if (was && chdir(was->proj.root)) { }
    a->w = was;
}

/* ---- the lock ------------------------------------------------------------------------------- */

static int lock_project(ws *w, char *why, size_t n) {
    char *dir = xprintf("%s/.hxide", w->proj.root), *path = xprintf("%s/lock", dir);
    mkdirs(dir);
    w->lock_fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    int held = 0;
    if (w->lock_fd >= 0 && flock(w->lock_fd, LOCK_EX | LOCK_NB)) {
        held = errno == EWOULDBLOCK;
        close(w->lock_fd);
        w->lock_fd = -1;
    }
    if (held) snprintf(why, n, "%s is open in another hxide window too: they share build/, dist/ and its breakpoints", w->proj.name);
    else if (w->lock_fd >= 0) {
        char pid[32];
        int len = snprintf(pid, sizeof pid, "%d\n", (int)getpid());
        if (ftruncate(w->lock_fd, 0) || write(w->lock_fd, pid, (size_t)len) < 0) { }
    }
    free(dir); free(path);
    return held;
}

/* ---- opening and closing -------------------------------------------------------------------- */

ws *ws_find(app *a, const char *file) {
    for (int i = 0; i < a->nprojs; i++) if (!strcmp(a->projs[i]->proj.file, file)) return a->projs[i];
    return NULL;
}

/* Load a project and set it up in the background; NULL and err if it can't. */
ws *ws_open(app *a, const char *path, char *err, size_t nerr) {
    ws *w = xmalloc(sizeof *w);
    memset(w, 0, sizeof *w);
    w->a = a;
    w->lock_fd = -1;
    if (proj_load(path, &w->proj, err, nerr)) { free(w); return NULL; }
    ws *dup = ws_find(a, w->proj.file);
    if (dup) { proj_free(&w->proj); free(w); return dup; }
    snprintf(w->config, sizeof w->config, "debug");
    w->out_follow = 1;
    pthread_mutex_init(&w->mtx, NULL);
    a->projs = xrealloc(a->projs, sizeof *a->projs * (size_t)(a->nprojs + 1));
    a->projs[a->nprojs++] = w;
    ws *was = ws_enter(a, w);
    char why[600];
    int shared = lock_project(w, why, sizeof why);
    w->tree = ftree_scan(&w->proj, NULL);
    w->nrows = ftree_project_rows(w->tree, &w->rows);
    dview_init(a);
    browser_init_root(a);
    if (a->ui && a->code_body) lang_start(a);           /* once the window is up: else ui_main starts it */
    if (shared) { app_status(a, DIAG_WARNING, "%s", why); out_add_at(a, why, DIAG_WARNING, "", 0, 0); }
    ws_leave(a, was ? was : w);
    if (a->ptabs) hxu_invalidate(a->ptabs);
    return w;
}

/* everything a project holds; the window stays */
static void ws_free(app *a, ws *w) {
    ws *was = ws_enter(a, w);
    if (w->running && w->pid > 0) kill(-w->pid, SIGTERM);
    if (w->running) { pthread_join(w->reader, NULL); close(w->out_fd); }
    lang_stop(a);
    lang_free(a);
    nav_free(a);
    dview_free(a);
    browser_free_root(a);
    out_clear(a);
    free(w->out);
    free(w->rows);
    ftree_free(w->tree);
    docs_free(a);
    free(w->selected); free(w->running);
    buf_free(&w->pending); buf_free(&w->partial);
    pthread_mutex_destroy(&w->mtx);
    if (w->lock_fd >= 0) close(w->lock_fd);           /* the file stays: the lock is the flock, gone with the fd */
    ws_leave(a, was == w ? NULL : was);
    proj_free(&w->proj);
    free(w);
}

static void retitle(app *a) {
    ws *w = a->w;
    char *t = w->cur ? xprintf("%s%s - %s - hxide", ed_modified(&w->cur->ed) ? "* " : "", w->cur->rel, w->proj.name)
                     : xprintf("%s - hxide", w->proj.name);
    hxu_window_title(a->ui, t);
    free(t);
}

/* Put a project on screen: every pane shows its state from now on. */
void project_show(app *a, ws *w) {
    if (!w) return;
    menu_close(a);
    lang_comp_close(a);
    a->vis = w;
    ws_enter(a, w);
    a->tree_hover = a->tab_hover = a->bro_hover = a->out_hover = a->dbg_hover = -1;
    a->watch_editing = 0;
    a->close_warned = 0;
    tree_refresh(a);
    browser_rows(a);
    tabs_reveal(a);
    app_relayout(a);                                 /* its debug pane, open or not */
    if (w->seen_stop && w->dbg.state == DBG_STOPPED) {   /* it stopped while you were away: show where */
        w->seen_stop = 0;
        debug_show_stop(a);
    } else w->seen_stop = 0;
    w->dbg_exited = 0;
    if (w->cur) { hxu_focus(a->code_body); code_changed(a); }
    retitle(a);
    chrome_refresh(a);
    hxu_invalidate(a->code_body);
    hxu_invalidate(a->out_body);
    hxu_invalidate(a->dbg_body);
    hxu_invalidate(a->tree_body);
    hxu_invalidate(a->status);
    if (a->ptabs) hxu_invalidate(a->ptabs);
}

/* close a project's tab; 0 if it went */
int project_close(app *a, ws *w) {
    if (a->nprojs == 1) { app_status(a, DIAG_NOTE, "%s is the only project open (Ctrl+Q quits)", w->proj.name); return -1; }
    ws *was = ws_enter(a, w);
    int unsaved = docs_modified(a);
    ws_leave(a, was);
    if (unsaved && !w->close_warned_proj) {
        w->close_warned_proj = 1;
        app_status(a, DIAG_WARNING, "%s has %d unsaved file%s: close its tab again to close it without saving", w->proj.name, unsaved, unsaved == 1 ? "" : "s");
        return -1;
    }
    int at = 0;
    while (at < a->nprojs && a->projs[at] != w) at++;
    memmove(a->projs + at, a->projs + at + 1, sizeof *a->projs * (size_t)(a->nprojs - at - 1));
    a->nprojs--;
    char name[256];
    snprintf(name, sizeof name, "%s", w->proj.name);
    if (a->vis == w) {
        ws *next = a->projs[at < a->nprojs ? at : a->nprojs - 1];
        a->vis = next;
        a->w = next;
    }
    ws_free(a, w);
    project_show(a, a->vis);
    app_status(a, DIAG_NONE, "closed the project %s", name);
    return 0;
}

static void open_done(app *a, const char *path) {
    char err[1024];
    ws *w = ws_open(a, path, err, sizeof err);
    if (!w) { app_status(a, DIAG_ERROR, "%s", err); return; }
    project_show(a, w);
    app_status(a, DIAG_OK, "opened %s (%s)", w->proj.name, w->proj.file);
}

void project_open_dialog(app *a) { dialog_browse(a, BROWSE_PROJECT); }
void project_open_path(app *a, const char *path) { open_done(a, path); }
void project_close_shown(app *a) { project_close(a, a->vis); }
void project_step(app *a, int dir) {
    if (a->nprojs < 2) return;
    int at = 0;
    while (at < a->nprojs && a->projs[at] != a->vis) at++;
    project_show(a, a->projs[(at + dir + a->nprojs) % a->nprojs]);
}

/* ---- the tab row --------------------------------------------------------------------------- */

static hxu_unit ptab_w(app *a, int i) {
    hxu_unit w = HXU_DP(30) + text_width(a->sans, a->fs, a->projs[i]->proj.name) + CLOSE_W + HXU_DP(8);
    return w < PTAB_MIN ? PTAB_MIN : w > PTAB_MAX ? PTAB_MAX : w;
}

static int ptab_at(app *a, hxu_unit x) {
    hxu_unit t = 0;
    for (int i = 0; i < a->nprojs; i++) { hxu_unit w = ptab_w(a, i); if (x >= t && x < t + w) return i; t += w; }
    return x >= t && x < t + HXU_DP(30) ? a->nprojs : -1;   /* nprojs: the + */
}

static int on_close(app *a, int i, hxu_unit x) {
    hxu_unit r = 0;
    for (int j = 0; j <= i; j++) r += ptab_w(a, j);
    return x >= r - CLOSE_W - HXU_DP(6) && x < r - HXU_DP(4);
}

/* how the project's doing, for its dot: 0 nothing to say */
static hxu_color state_color(const ws *w) {
    if (w->dbg.state == DBG_STOPPED) return w->seen_stop ? 0xFFFFB020u : C_WARN;
    if (w->dbg.state == DBG_RUNNING || w->dbg.state == DBG_STARTING) return C_OK;
    if (w->running) return C_ACCENT;
    if (w->dbg_exited) return C_DIM;
    return 0;
}

static void ptabs_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, 0xFF26282Bu);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit x = 0, cy = b.h / 2, base = (b.h + a->ascent) / 2 - HXU_DP(1);
    for (int i = 0; i < a->nprojs; i++) {
        ws *w = a->projs[i];
        hxu_unit tw = ptab_w(a, i);
        int vis = w == a->vis, hov = i == a->ptab_hover;
        hxu_fill(c, (hxu_rect){ x, 0, tw, b.h - (vis ? 0 : HXU_DP(1)) }, 0, vis ? C_PANEL : hov ? C_HOVER : 0xFF26282Bu);
        if (vis) hxu_fill(c, (hxu_rect){ x, b.h - HXU_DP(2), tw, HXU_DP(2) }, 0, C_ACCENT);
        hxu_fill(c, (hxu_rect){ x + tw - HXU_DP(1), HXU_DP(5), HXU_DP(1), b.h - HXU_DP(10) }, 0, C_LINE);
        hxu_color dot = state_color(w);
        if (dot) {
            hxu_unit r = w->seen_stop ? HXU_DP(9) : HXU_DP(8);
            hxu_fill_ellipse(c, (hxu_rect){ x + HXU_DP(11) - r / 2, cy - r / 2, r, r }, dot);
        } else hxu_stroke_ellipse(c, (hxu_rect){ x + HXU_DP(8), cy - HXU_DP(3), HXU_DP(6), HXU_DP(6) }, HXU_DP(1), C_FAINT);
        hxu_draw_text(c, a->sans, a->fs, x + HXU_DP(22), base, w->proj.name, -1, vis ? C_TEXT : C_DIM);
        if (hov) {
            hxu_unit cx = x + tw - HXU_DP(6) - CLOSE_W / 2, d = HXU_DP(3.5);
            if (a->ptab_hover_close) hxu_fill(c, (hxu_rect){ cx - HXU_DP(9), cy - HXU_DP(9), HXU_DP(18), HXU_DP(18) }, HXU_DP(4), 0xFF45484Du);
            hxu_line(c, cx - d, cy - d, cx + d, cy + d, HXU_DP(1.4), HXU_CAP_ROUND, C_DIM);
            hxu_line(c, cx - d, cy + d, cx + d, cy - d, HXU_DP(1.4), HXU_CAP_ROUND, C_DIM);
        }
        x += tw;
    }
    hxu_unit px = x + HXU_DP(15), d = HXU_DP(5);       /* + opens another */
    if (a->ptab_hover == a->nprojs) hxu_fill(c, (hxu_rect){ x + HXU_DP(4), HXU_DP(4), HXU_DP(22), b.h - HXU_DP(8) }, HXU_DP(4), C_HOVER);
    hxu_line(c, px - d, cy, px + d, cy, HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
    hxu_line(c, px, cy - d, px, cy + d, HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
}

static void m_close(app *a, void *arg) { project_close(a, arg); }
static void m_show_file(app *a, void *arg) {
    ws *w = arg;
    hxu_clipboard_set(a->ui, w->proj.file, (int)strlen(w->proj.file));
    app_status(a, DIAG_NONE, "copied %s", w->proj.file);
}

static int ptabs_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type != HXU_EV_POINTER_MOVE && e->type != HXU_EV_POINTER_DOWN && e->type != HXU_EV_LEAVE) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: {
        int h = ptab_at(a, p->x), hc = h >= 0 && h < a->nprojs && on_close(a, h, p->x);
        if (h != a->ptab_hover || hc != a->ptab_hover_close) {
            a->ptab_hover = h;
            a->ptab_hover_close = hc;
            hxu_invalidate(s);
            if (h >= 0 && h < a->nprojs) app_status(a, DIAG_NONE, "%s", a->projs[h]->proj.file);
            else if (h == a->nprojs) app_status(a, DIAG_NONE, "open another project (Ctrl+Shift+O)");
        }
        return 1;
    }
    case HXU_EV_LEAVE: a->ptab_hover = -1; a->ptab_hover_close = 0; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = ptab_at(a, p->x);
        if (i < 0) return 1;
        if (i == a->nprojs) { project_open_dialog(a); return 1; }
        ws *w = a->projs[i];
        if (p->button == HXU_BUTTON_MIDDLE || (p->button == HXU_BUTTON_LEFT && on_close(a, i, p->x))) { project_close(a, w); a->ptab_hover = -1; return 1; }
        if (p->button == HXU_BUTTON_RIGHT) {
            mitem m[] = {
                { "Close Project", NULL, -1, a->nprojs > 1, 0, m_close, w },
                { "Copy Project File Path", NULL, -1, 1, 0, m_show_file, w },
            };
            menu_popup(a, p->gx, p->gy, m, 2);
            return 1;
        }
        if (w != a->vis) project_show(a, w);
        return 1;
    }
    }
    return 0;
}

void projects_build(app *a) {
    a->ptab_hover = -1;
    a->ptabs = hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = "projects",
        .anchor = { 0, 0, 65536, 0 }, .t = MENUBAR_H, .b = MENUBAR_H + PTABS_H, .draw = ptabs_draw, .on = ptabs_on, .user = a });
}

void projects_free(app *a) {
    while (a->nprojs) {
        ws *w = a->projs[--a->nprojs];
        a->vis = a->w = w;
        ws_free(a, w);
    }
    free(a->projs);
    a->projs = NULL;
    a->w = a->vis = NULL;
}

/* something about a background project worth knowing: the tab's dot changes */
void projects_changed(app *a) { if (a->ptabs) hxu_invalidate(a->ptabs); }
