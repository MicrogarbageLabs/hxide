/* app.c -- the window: layout, toolbar, splitters, keys, and builds in the background. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ui.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define TOOLBAR_H HXU_DP(38)
#define STATUS_H  HXU_DP(24)
#define SPLIT     HXU_DP(5)

/* ---- fonts ------------------------------------------------------------------------- */

static char *load_font(const char *env, const char *const *paths, const char **used, size_t *n) {
    const char *e = getenv(env);
    if (e && *e) { *used = e; return read_file(e, n); }
    for (int i = 0; paths[i]; i++) {
        char *t = read_file(paths[i], n);
        if (t) { *used = paths[i]; return t; }
    }
    return NULL;
}

static int fonts(app *a) {
    static const char *const mono[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/dejavu/DejaVuSansMono.ttf", NULL };
    static const char *const sans[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf", NULL };
    const char *mu = NULL, *su = NULL;
    size_t mn = 0, sn = 0;
    a->mono_ttf = load_font("HXIDE_MONO_FONT", mono, &mu, &mn);
    a->sans_ttf = load_font("HXIDE_FONT", sans, &su, &sn);
    if (!a->mono_ttf) { fprintf(stderr, "hxide: no monospace font found (set HXIDE_MONO_FONT to a .ttf)\n"); return -1; }
    a->mono = hxu_font_new(a->ui, a->mono_ttf, mn, 0);
    if (a->sans_ttf) a->sans = hxu_font_new(a->ui, a->sans_ttf, sn, 0);
    if (!a->sans) a->sans = a->mono;
    if (!a->mono) { fprintf(stderr, "hxide: %s isn't a font hxui can read\n", mu); return -1; }
    a->fs = HXU_DP(13);
    hxu_text_metrics m = hxu_text_measure(a->mono, a->fs, "M", 1);
    a->char_w = m.width;
    a->ascent = m.ascent;
    a->row_h = m.ascent + m.descent + HXU_DP(5);
    return 0;
}

/* ---- the status bar --------------------------------------------------------------- */

void app_status(app *a, int kind, const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    vsnprintf(a->status_text, sizeof a->status_text, fmt, v);
    va_end(v);
    a->status_kind = kind;
    if (a->status) hxu_invalidate(a->status);
}

static void status_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, 0, b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit base = (b.h + a->ascent) / 2;
    const ldiag *g = a->cur && a->cur->ok ? lang_diag_at(a->cur, a->cur->ed.cur.line, a->cur->ed.cur.col) : NULL;
    hxu_unit left = g ? hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(10), base, g->msg, -1, g->severity == 1 ? C_ERROR : g->severity == 2 ? C_WARN : C_DIM)
                      : hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(10), base, a->status_text, -1,
                                      a->status_kind == DIAG_NONE ? C_DIM : diag_color(a->status_kind));
    const char *pf = strrchr(a->proj.file, '/');
    char right[700], where[64] = "";
    if (a->cur && a->cur->ok)
        snprintf(where, sizeof where, "Ln %d, Col %d%s   ", a->cur->ed.cur.line + 1,
                 ed_vis_col(&a->cur->ed, a->cur->ed.cur.line, a->cur->ed.cur.col) + 1, ed_modified(&a->cur->ed) ? "   unsaved" : "");
    snprintf(right, sizeof right, "%s%s   %s", where, a->doc_rel ? a->doc_rel : "", pf ? pf + 1 : a->proj.file);
    hxu_unit w = text_width(a->sans, HXU_DP(12), right);
    if (HXU_DP(10) + left + HXU_DP(24) + w < b.w)       /* only where it fits */
        hxu_draw_text(c, a->sans, HXU_DP(12), b.w - w - HXU_DP(10), base, right, -1, C_FAINT);
}

/* ---- toolbar buttons -------------------------------------------------------------------- */

typedef struct button {
    app        *a;
    const char *label, *alt;                             /* alt: the widest it says, for its size */
    void      (*act)(app *);
    int       (*live)(app *);                            /* can be pressed now */
    const char *(*says)(app *);                          /* what it says now; NULL: label */
    int         hover, down;
} button;

static void btn_draw(hxu_surface *s, hxu_canvas *c) {
    button *b = hxu_user(s);
    app *a = b->a;
    hxu_rect r = hxu_bounds(s);
    int dim = b->live && !b->live(a);
    hxu_color bg = b->down ? C_SEL : b->hover && !dim ? C_HOVER : C_PANEL;
    if (b->act == NULL) bg = C_BG;                       /* the config switch */
    hxu_fill(c, r, HXU_DP(5), bg);
    const char *label = !b->act ? a->config : b->says ? b->says(a) : b->label;
    hxu_unit w = text_width(a->sans, a->fs, label);
    hxu_draw_text(c, a->sans, a->fs, (r.w - w) / 2, (r.h + a->ascent) / 2 - HXU_DP(1), label, -1,
                  dim ? C_FAINT : b->act ? C_TEXT : C_ACCENT);
}

static void toggle_config(app *a) {
    a->config = strcmp(a->config, "debug") ? "debug" : "release";
    app_status(a, DIAG_NONE, "config: %s", a->config);
    hxu_invalidate(a->config_btn);
}

static int btn_on(hxu_surface *s, hxu_event *e) {
    button *b = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_ENTER: b->hover = 1; hxu_invalidate(s); return 1;
    case HXU_EV_LEAVE: b->hover = 0; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: b->down = 1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_UP: {
        hxu_rect r = hxu_bounds(s);
        int inside = p->x >= 0 && p->y >= 0 && p->x < r.w && p->y < r.h;
        b->down = 0;
        hxu_invalidate(s);
        if (inside && (!b->live || b->live(b->a))) { if (b->act) b->act(b->a); else toggle_config(b->a); }
        hxu_invalidate(b->a->toolbar);
        return 1;
    }
    }
    return 0;
}

static void act_build(app *a) { app_run(a, "build"); }
static void act_test(app *a) { app_run(a, "test"); }
static void act_clean(app *a) { app_run(a, "clean"); }
static void act_over(app *a) { dbg_next(&a->dbg); }
static void act_into(app *a) { dbg_step_in(&a->dbg); }
static void act_out(app *a) { dbg_step_out(&a->dbg); }
static void act_stop(app *a) { if (a->running) app_stop(a); else dbg_stop(&a->dbg); }
static int idle(app *a) { return !a->running; }
static int can_debug(app *a) { return a->dbg.state == DBG_STOPPED || (!a->running && a->dbg.state == DBG_OFF); }
static int stopped(app *a) { return a->dbg.state == DBG_STOPPED; }
static int stoppable(app *a) { return a->running || a->dbg.state != DBG_OFF; }
static const char *debug_says(app *a) { return a->dbg.state == DBG_STOPPED ? "Continue" : "Debug"; }

static button buttons[] = {
    { NULL, "Build", NULL, act_build, idle, NULL, 0, 0 }, { NULL, "Test", NULL, act_test, idle, NULL, 0, 0 },
    { NULL, "Clean", NULL, act_clean, idle, NULL, 0, 0 },
    { NULL, "Debug", "Continue", debug_continue_or_start, can_debug, debug_says, 0, 0 },
    { NULL, "Over", NULL, act_over, stopped, NULL, 0, 0 }, { NULL, "Into", NULL, act_into, stopped, NULL, 0, 0 },
    { NULL, "Out", NULL, act_out, stopped, NULL, 0, 0 },
    { NULL, "Stop", NULL, act_stop, stoppable, NULL, 0, 0 }, { NULL, "config", "release", NULL, NULL, NULL, 0, 0 },
};

static void bar_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit w = text_width(a->sans, a->fs, a->proj.name);
    hxu_draw_text(c, a->sans, a->fs, b.w - w - HXU_DP(14), (b.h + a->ascent) / 2 - HXU_DP(1), a->proj.name, -1, C_DIM);
}

static void toolbar(app *a) {
    a->toolbar = hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = "toolbar",
        .anchor = { 0, 0, 65536, 0 }, .b = TOOLBAR_H, .draw = bar_draw, .user = a });
    hxu_unit x = HXU_DP(8);
    for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; i++) {
        button *b = &buttons[i];
        b->a = a;
        hxu_unit w = text_width(a->sans, a->fs, b->alt ? b->alt : b->label) + HXU_DP(24);
        if (!b->act || b->act == debug_continue_or_start) x += HXU_DP(12);   /* in groups */
        hxu_surface *s = hxu_surface_new(a->toolbar, &(hxu_surface_desc){ .name = b->label,
            .anchor = HXU_PIN(0, 0), .l = x, .t = HXU_DP(6), .r = x + w, .b = TOOLBAR_H - HXU_DP(7),
            .draw = btn_draw, .on = btn_on, .user = b });
        if (!b->act) a->config_btn = s;
        x += w + HXU_DP(4);
    }
}

/* ---- splitters --------------------------------------------------------------------------- */

static void split_draw(hxu_surface *s, hxu_canvas *c) {
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    if (b.w < b.h) hxu_fill(c, (hxu_rect){ b.w / 2, 0, HXU_DP(1), b.h }, 0, C_LINE);
    else hxu_fill(c, (hxu_rect){ 0, b.h / 2, b.w, HXU_DP(1) }, 0, C_LINE);
}

static int split_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    int vertical = s == a->vsplit || s == a->dsplit;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_ENTER: hxu_set_cursor(a->ui, vertical ? HXU_CURSOR_RESIZE_H : HXU_CURSOR_RESIZE_V); return 1;
    case HXU_EV_LEAVE: if (!p->buttons) hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); return 1;
    case HXU_EV_POINTER_UP: hxu_set_cursor(a->ui, HXU_CURSOR_ARROW); return 1;
    case HXU_EV_POINTER_MOVE: {
        if (!(p->buttons & 1)) return 1;
        hxu_rect root = hxu_bounds(hxu_root(a->ui));
        if (s == a->dsplit) {
            a->dbg_w = root.w - p->gx - SPLIT / 2;
            if (a->dbg_w < HXU_DP(160)) a->dbg_w = HXU_DP(160);
            if (a->dbg_w > root.w - a->tree_w - HXU_DP(200)) a->dbg_w = root.w - a->tree_w - HXU_DP(200);
        } else if (vertical) {
            a->tree_w = p->gx - SPLIT / 2;
            if (a->tree_w < HXU_DP(120)) a->tree_w = HXU_DP(120);
            if (a->tree_w > root.w - HXU_DP(200) - (a->dbg_shown ? a->dbg_w : 0)) a->tree_w = root.w - HXU_DP(200) - (a->dbg_shown ? a->dbg_w : 0);
        } else {
            a->out_h = root.h - STATUS_H - p->gy - SPLIT / 2;
            if (a->out_h < HXU_DP(60)) a->out_h = HXU_DP(60);
            if (a->out_h > root.h - TOOLBAR_H - STATUS_H - HXU_DP(100)) a->out_h = root.h - TOOLBAR_H - STATUS_H - HXU_DP(100);
        }
        app_relayout(a);
        return 1;
    }
    }
    return 0;
}

void app_relayout(app *a) {
    hxu_unit tw = a->tree_w, oh = a->out_h, dw = a->dbg_shown ? a->dbg_w : 0, rw = dw ? dw + SPLIT : 0;
    hxu_set_anchor(a->tree_pane, (hxu_anchor){ 0, 0, 0, 65536 }, 0, TOOLBAR_H, tw, -STATUS_H);
    hxu_set_anchor(a->vsplit, (hxu_anchor){ 0, 0, 0, 65536 }, tw, TOOLBAR_H, tw + SPLIT, -STATUS_H);
    hxu_set_anchor(a->code_pane, HXU_STRETCH, tw + SPLIT, TOOLBAR_H, -rw, -(STATUS_H + oh + SPLIT));
    hxu_set_anchor(a->hsplit, (hxu_anchor){ 0, 65536, 65536, 65536 }, tw + SPLIT, -(STATUS_H + oh + SPLIT), -rw, -(STATUS_H + oh));
    hxu_set_anchor(a->out_pane, (hxu_anchor){ 0, 65536, 65536, 65536 }, tw + SPLIT, -(STATUS_H + oh), -rw, -STATUS_H);
    hxu_set_anchor(a->dsplit, (hxu_anchor){ 65536, 0, 65536, 65536 }, -rw, TOOLBAR_H, -dw, -STATUS_H);   /* nothing wide when hidden */
    hxu_set_anchor(a->dbg_pane, (hxu_anchor){ 65536, 0, 65536, 65536 }, -dw, TOOLBAR_H, 0, -STATUS_H);
}

/* ---- files ---------------------------------------------------------------------------------- */

void app_open(app *a, const char *rel, int line) {
    /* a path the compiler gave in full, inside the project: the project's name for it */
    size_t rn = strlen(a->proj.root);
    if (rel[0] == '/' && !strncmp(rel, a->proj.root, rn) && rel[rn] == '/') rel += rn + 1;
    doc *d = doc_open(a, rel);
    a->cur = d;
    a->doc_rel = d->rel;
    free(a->selected);
    a->selected = xstrdup(rel);
    ftree_reveal(a->tree, rel);
    tree_refresh(a);
    d->mark_line = line;
    if (line > 0 && d->ok) {
        ed_set_cursor(&d->ed, (epos){ line - 1, 0 }, 0);
        ed_move(&d->ed, M_HOME, 0);                     /* at the line's first word */
        code_scroll_to_line(a, line);
    }
    hxu_focus(a->code_body);
    code_changed(a);
    char *title = xprintf("%s%s - %s - hxide", ed_modified(&d->ed) ? "* " : "", rel, a->proj.name);
    hxu_window_title(a->ui, title);
    free(title);
}

void app_toggle_exclude(app *a, const char *rel) {
    int now = proj_classify(&a->proj, rel);
    char err[512] = "";
    if (proj_set_excluded(&a->proj, rel, now != FILE_EXCLUDED, err, sizeof err)) {
        app_status(a, DIAG_ERROR, "%s", err);
        if (!a->proj.file) { fprintf(stderr, "hxide: %s\n", err); hxu_quit(a->ui, 1); }
        return;
    }
    ftree_classify(a->tree, &a->proj);
    tree_refresh(a);
    int k = proj_classify(&a->proj, rel);
    app_status(a, DIAG_NONE, "%s is %s", rel, k == FILE_EXCLUDED ? "excluded" : k == FILE_TEST ? "built as a test" : "built");
}

/* ---- builds in the background -------------------------------------------------------------- */
/* The child is this same program's command line (`hxide -p PROJECT build debug`), in
   its own process group so Stop ends the compilers too. A thread reads what it
   says and posts once to the UI thread, which takes everything read so far. */

static void drain(hxu *ui, void *arg);

static void *reader(void *arg) {
    app *a = arg;
    char chunk[8192];
    for (;;) {
        ssize_t n = read(a->out_fd, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        pthread_mutex_lock(&a->mtx);
        if (n > 0) buf_add(&a->pending, chunk, (size_t)n);
        else {
            int st = 0;
            while (waitpid(a->pid, &st, 0) < 0 && errno == EINTR) { }
            a->exit_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
            a->eof = 1;
        }
        int post = !a->posted;
        a->posted = 1;
        pthread_mutex_unlock(&a->mtx);
        if (post) while (hxu_post(a->ui, drain, a) < 0) usleep(1000);
        if (n <= 0) break;
    }
    return NULL;
}

static void drain(hxu *ui, void *arg) {
    (void)ui;
    app *a = arg;
    pthread_mutex_lock(&a->mtx);
    buf_add(&a->partial, a->pending.s ? a->pending.s : "", a->pending.n);
    a->pending.n = 0;
    int eof = a->eof, status = a->exit_status;
    a->posted = 0;
    pthread_mutex_unlock(&a->mtx);
    char *s = a->partial.s, *nl;
    while (s && (nl = strchr(s, '\n'))) { *nl = 0; out_add(a, s); s = nl + 1; }
    size_t rest = s ? strlen(s) : 0;
    if (rest && eof) { out_add(a, s); rest = 0; }
    if (s && s != a->partial.s) memmove(a->partial.s, s, rest + 1);
    a->partial.n = rest;
    if (!eof) return;

    pthread_join(a->reader, NULL);
    close(a->out_fd);
    int errors = 0, warnings = 0;                       /* each place once: a failure is shown more than once */
    for (int i = 0; i < a->nout; i++) {
        const diag *d = &a->out[i].d;
        int bad = d->kind == DIAG_ERROR || d->kind == DIAG_FAIL, warn = d->kind == DIAG_WARNING;
        if (!bad && !warn) continue;
        int seen = 0;
        for (int j = 0; j < i && !seen && d->line; j++)
            seen = a->out[j].d.line == d->line && !strcmp(a->out[j].d.file, d->file) &&
                   (a->out[j].d.kind == DIAG_WARNING) == warn;
        if (seen) continue;
        errors += bad;
        warnings += warn;
    }
    const char *what = a->running;
    if (status == 0) app_status(a, warnings ? DIAG_WARNING : DIAG_OK, "%s %s: done%s", what, a->config, warnings ? " (with warnings)" : "");
    else if (status >= 128) app_status(a, DIAG_ERROR, "%s %s: stopped", what, a->config);
    else app_status(a, DIAG_ERROR, "%s %s: failed (%d error%s)", what, a->config, errors, errors == 1 ? "" : "s");
    out_add(a, "");
    free(a->running);
    a->running = NULL;
    a->pid = 0;
    a->eof = 0;
    hxu_invalidate(a->toolbar);
    fnode *t = ftree_scan(&a->proj, a->tree);           /* files may have come or gone */
    ftree_free(a->tree);
    a->tree = t;
    tree_refresh(a);
    debug_built(a, status == 0);
}

void app_run(app *a, const char *cmd) {
    if (a->running) { app_status(a, DIAG_WARNING, "%s is still running (Esc stops it)", a->running); return; }
    if (strcmp(cmd, "clean") && docs_save_all(a) < 0) return;   /* what's built is what's on screen */
    int fd[2];
    if (pipe(fd)) { app_status(a, DIAG_ERROR, "can't run %s: %s", cmd, strerror(errno)); return; }
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); app_status(a, DIAG_ERROR, "can't run %s: %s", cmd, strerror(errno)); return; }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(fd[1], 1); dup2(fd[1], 2);
        close(fd[0]); close(fd[1]);
        int null = open("/dev/null", O_RDONLY);
        if (null >= 0) { dup2(null, 0); close(null); }
        execl("/proc/self/exe", "hxide", "-p", a->proj.file, cmd, a->config, (char *)NULL);
        fprintf(stderr, "hxide: can't run itself: %s\n", strerror(errno));
        _exit(127);
    }
    setpgid(pid, pid);
    close(fd[1]);
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    a->pid = pid;
    a->out_fd = fd[0];
    a->running = xstrdup(cmd);
    out_clear(a);
    char line[300];
    snprintf(line, sizeof line, "$ hxide %s %s", cmd, a->config);
    out_add(a, line);
    app_status(a, DIAG_NONE, "%s %s...", cmd, a->config);
    hxu_invalidate(a->toolbar);
    if (pthread_create(&a->reader, NULL, reader, a)) {
        kill(-pid, SIGKILL);
        app_status(a, DIAG_ERROR, "can't start a thread");
    }
}

void app_stop(app *a) {
    if (a->running && a->pid > 0) kill(-a->pid, SIGTERM);
}

/* ---- keys ------------------------------------------------------------------------------------ */

/* quitting with unsaved files: the first try says so, the second quits */
static int may_quit(app *a) {
    int n = docs_modified(a);
    if (!n || a->close_warned) return 1;
    a->close_warned = 1;
    app_status(a, DIAG_WARNING, "%d file%s not saved: Ctrl+Shift+S saves all; close again to quit without saving", n, n == 1 ? "" : "s");
    return 0;
}

static int root_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->type == HXU_EV_WAKE) { caret_wake(a, *(uint64_t *)e->data); lang_tick(a, *(uint64_t *)e->data); return 1; }
    if (e->type == HXU_EV_CLOSE) { if (!may_quit(a)) return 1; app_stop(a); return 0; }   /* unhandled: quit */
    if (e->type != HXU_EV_KEY_DOWN || e->phase == HXU_PHASE_CAPTURE) return 0;
    hxu_key *k = e->data;
    int ctrl = (k->mods & HXU_MOD_CTRL) != 0, shift = (k->mods & HXU_MOD_SHIFT) != 0;
    if (ctrl && k->key == 'b') { app_run(a, "build"); return 1; }
    if (ctrl && k->key == 't') { app_run(a, "test"); return 1; }
    if (ctrl && k->key == 'r') { toggle_config(a); return 1; }
    if (ctrl && k->key == 'q') { if (may_quit(a)) { app_stop(a); hxu_quit(a->ui, 0); } return 1; }
    if (ctrl && shift && k->key == 'f') { project_search(a); return 1; }
    if (k->key == HXU_KEY_F1 + 11) { lang_goto_def(a); return 1; }                  /* F12 */
    if (k->key == HXU_KEY_F1 + 4) { if (shift) dbg_stop(&a->dbg); else debug_continue_or_start(a); return 1; }   /* F5 */
    if (k->key == HXU_KEY_F1 + 5) { dbg_pause(&a->dbg); return 1; }                 /* F6 */
    if (k->key == HXU_KEY_F1 + 8) { if (shift) debug_add_watch_at_caret(a); else debug_toggle_bp(a); return 1; }   /* F9 */
    if (k->key == HXU_KEY_F1 + 9) { dbg_next(&a->dbg); hxu_invalidate(a->toolbar); return 1; }   /* F10 */
    if (k->key == HXU_KEY_F1 + 10) { if (shift) dbg_step_out(&a->dbg); else dbg_step_in(&a->dbg); hxu_invalidate(a->toolbar); return 1; }   /* F11 */
    if ((k->mods & HXU_MOD_ALT) && k->key == HXU_KEY_LEFT) { lang_go_back(a); return 1; }
    if (ctrl && k->key == 'f') { find_show(a, 0); return 1; }
    if (ctrl && k->key == 'h') { find_show(a, 1); return 1; }
    if (ctrl && shift && k->key == 's') {
        int n = docs_save_all(a);
        if (n >= 0) app_status(a, DIAG_OK, "saved %d file%s", n, n == 1 ? "" : "s");
        a->close_warned = 0;
        code_changed(a);
        return 1;
    }
    if (k->key == HXU_KEY_F1 + 2) {                     /* F3, Shift+F3: the next and previous match */
        if (!a->find_open) find_show(a, 0);
        else {
            char *needle = ed_text(&a->find.ed, NULL);
            if (*needle && a->cur && a->cur->ok) { ed_find(&a->cur->ed, needle, a->find_flags | (shift ? FIND_BACK : 0)); code_changed(a); }
            free(needle);
            hxu_invalidate(a->find_bar);
        }
        return 1;
    }
    if (k->key == HXU_KEY_ESCAPE && a->find_open && !a->running) { find_hide(a); return 1; }
    if (k->key == HXU_KEY_ESCAPE && a->running) { app_stop(a); return 1; }
    if (k->key == HXU_KEY_F1 + 3 || (k->key == HXU_KEY_F1 + 7 && !ctrl)) {   /* F4 / F8: the next error */
        for (int i = 0; i < a->nout; i++) {
            int at = (a->out_hover + 1 + i) % a->nout;
            if (a->out[at].d.line > 0 && (a->out[at].d.kind == DIAG_ERROR || a->out[at].d.kind == DIAG_FAIL)) {
                a->out_hover = at;
                app_open(a, a->out[at].d.file, a->out[at].d.line);
                return 1;
            }
        }
        return 1;
    }
    return 0;
}

/* ---- screenshots, for checking the window from a script ------------------------------------ */

static int shot(app *a) {
    int w, h;
    hxu_size_px(a->ui, &w, &h);
    uint32_t *px = xmalloc(sizeof *px * (size_t)w * (size_t)h);
    int rc = hxu_screenshot(a->ui, px);
    if (!rc) {
        buf b = { 0 };
        buf_addf(&b, "P6\n%d %d\n255\n", w, h);
        for (int i = 0; i < w * h; i++) { char rgb[3] = { (char)(px[i] >> 16), (char)(px[i] >> 8), (char)px[i] }; buf_add(&b, rgb, 3); }
        rc = write_file(a->shot, b.s, b.n);
        buf_free(&b);
    }
    free(px);
    return rc;
}

/* ---- the window ------------------------------------------------------------------------------- */

static hxu_surface *pane(app *a, const char *name) {
    return hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = name, .anchor = HXU_STRETCH, .flags = HXU_CLIP });
}

int ui_main(const char *project_path, int argc, char **argv) {
    app *a = xmalloc(sizeof *a);
    memset(a, 0, sizeof *a);
    char err[1024];
    if (proj_load(project_path, &a->proj, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); free(a); return 2; }
    a->config = "debug";
    const char *open_rel = NULL, *run = NULL, *replay = NULL;
    strv breaks = { 0 }, watches = { 0 };
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--open") && i + 1 < argc) open_rel = argv[++i];
        else if (!strcmp(argv[i], "--run") && i + 1 < argc) run = argv[++i];
        else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) a->shot = argv[++i];
        else if (!strcmp(argv[i], "--replay") && i + 1 < argc) replay = argv[++i];
        else if (!strcmp(argv[i], "--break") && i + 1 < argc) sv_push(&breaks, argv[++i]);
        else if (!strcmp(argv[i], "--watch") && i + 1 < argc) sv_push(&watches, argv[++i]);
        else if (!strcmp(argv[i], "release") || !strcmp(argv[i], "debug")) a->config = argv[i];
        else { fprintf(stderr, "hxide: unknown option '%s'\n", argv[i]); proj_free(&a->proj); free(a); return 2; }
    }
    if (chdir(a->proj.root)) { perror(a->proj.root); return 2; }
    char *title = xprintf("%s - hxide", a->proj.name);
    a->ui = hxu_open(&(hxu_desc){ .title = title, .width = HXU_DP(1200), .height = HXU_DP(780),
                                  .background = C_BG, .glyph_atlas = 2048 });
    free(title);
    if (!a->ui) { fprintf(stderr, "hxide: can't open a window (no display?)\n"); proj_free(&a->proj); free(a); return 2; }
    if (fonts(a)) { hxu_close(a->ui); return 2; }
    pthread_mutex_init(&a->mtx, NULL);
    signal(SIGPIPE, SIG_IGN);

    a->tree_w = HXU_DP(260);
    a->out_h = HXU_DP(220);
    a->dbg_w = HXU_DP(340);
    dview_init(a);
    a->tree = ftree_scan(&a->proj, NULL);
    hxu_surface *root = hxu_root(a->ui);
    hxu_set_user(root, a);
    hxu_set_handler(root, root_on);
    toolbar(a);
    a->tree_pane = pane(a, "files");
    a->code_pane = pane(a, "editor");
    a->out_pane = pane(a, "out");
    a->dbg_pane = pane(a, "debug");
    a->vsplit = hxu_surface_new(root, &(hxu_surface_desc){ .name = "vsplit", .draw = split_draw, .on = split_on, .user = a });
    a->hsplit = hxu_surface_new(root, &(hxu_surface_desc){ .name = "hsplit", .draw = split_draw, .on = split_on, .user = a });
    a->dsplit = hxu_surface_new(root, &(hxu_surface_desc){ .name = "dsplit", .draw = split_draw, .on = split_on, .user = a });
    a->status = hxu_surface_new(root, &(hxu_surface_desc){ .name = "status", .anchor = { 0, 65536, 65536, 65536 },
        .t = -STATUS_H, .draw = status_draw, .user = a });
    tree_build(a, a->tree_pane);
    code_build(a, a->code_pane);
    out_build(a, a->out_pane);
    dview_build(a, a->dbg_pane);
    app_relayout(a);
    strv srcs = { 0 }, tests = { 0 };
    proj_scan(&a->proj, &srcs, &tests, NULL);
    app_status(a, DIAG_NONE, "%s: %d sources, %d tests", a->proj.name, srcs.n + a->proj.extern_src.n, tests.n);
    sv_free(&srcs); sv_free(&tests);
    for (int i = 0; i < 2; i++) hxu_step(a->ui, 0);      /* laid out before scrolling to anything */
    if (open_rel) {
        char *r = xstrdup(open_rel), *colon = strrchr(r, ':');
        int line = 0;
        if (colon && colon[1] >= '0' && colon[1] <= '9') { *colon = 0; line = atoi(colon + 1); }
        app_open(a, r, line);
        free(r);
    }
    lang_start(a);
    for (int i = 0; i < breaks.n; i++) {                 /* FILE:LINE */
        char *colon = strrchr(breaks.v[i], ':');
        if (!colon) continue;
        *colon = 0;
        char *path = doc_real_path(a, breaks.v[i]);
        if (dbg_bp_find(&a->dbg, path, atoi(colon + 1)) < 0) dbg_bp_toggle(&a->dbg, path, atoi(colon + 1));
        free(path);
    }
    for (int i = 0; i < watches.n; i++) dbg_watch_add(&a->dbg, watches.v[i]);
    if (watches.n) { a->dbg_shown = 1; app_relayout(a); }
    sv_free(&breaks); sv_free(&watches);
    if (run && !strcmp(run, "debug")) debug_start(a);
    else if (run) app_run(a, run);
    if (replay) {                                        /* an hxui recording: clicks and keys by surface */
        char *script = read_file(replay, NULL);
        if (!script || hxu_replay(a->ui, script)) fprintf(stderr, "hxide: %s: can't replay it all\n", replay);
        free(script);
    }

    int rc;
    if (a->shot) {                                       /* run until idle, then a picture */
        int idle = 0;
        while (hxu_step(a->ui, 0) && idle < 5) {
            int busy_lsp = a->lsp && lsp_alive(a->lsp) && (!lsp_ready(a->lsp) || a->comp_waiting || a->def_id || a->sync_due);
            idle = a->running || hxu_replaying(a->ui) || busy_lsp || debug_busy(a) ? 0 : idle + 1;
            hxu_wake_at(a->ui, hxu_time_us(a->ui) + 20000);
            hxu_step(a->ui, 1);
        }
        rc = shot(a) ? 1 : 0;
        if (replay && hxu_replay_missed(a->ui)) { fprintf(stderr, "hxide: the replay missed %d surfaces\n", hxu_replay_missed(a->ui)); rc = 1; }
    } else {
        rc = hxu_run(a->ui);
    }
    app_stop(a);
    if (a->running) { pthread_join(a->reader, NULL); close(a->out_fd); }
    lang_stop(a);
    lang_free(a);
    dview_free(a);
    out_clear(a);
    free(a->out);
    free(a->rows);
    ftree_free(a->tree);
    docs_free(a);
    ed_free(&a->find.ed); ed_free(&a->repl.ed);
    free(a->selected); free(a->running);
    buf_free(&a->pending); buf_free(&a->partial);
    if (a->sans != a->mono) hxu_font_free(a->sans);
    hxu_font_free(a->mono);
    hxu_close(a->ui);
    free(a->mono_ttf); free(a->sans_ttf);
    pthread_mutex_destroy(&a->mtx);
    proj_free(&a->proj);
    free(a);
    return rc;
}
