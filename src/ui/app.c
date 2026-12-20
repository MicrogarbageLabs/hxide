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
    int n = 0;
    if (a->w && a->vis && a->w != a->vis)                /* from a background tab: which one */
        n = snprintf(a->status_text, sizeof a->status_text, "%s: ", a->w->proj.name);
    vsnprintf(a->status_text + n, sizeof a->status_text - (size_t)n, fmt, v);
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
    const ldiag *g = a->w->cur && a->w->cur->ok ? lang_diag_at(a->w->cur, a->w->cur->ed.cur.line, a->w->cur->ed.cur.col) : NULL;
    hxu_unit left = g ? hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(10), base, g->msg, -1, g->severity == 1 ? C_ERROR : g->severity == 2 ? C_WARN : C_DIM)
                      : hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(10), base, a->status_text, -1,
                                      a->status_kind == DIAG_NONE ? C_DIM : diag_color(a->status_kind));
    const char *pf = strrchr(a->w->proj.file, '/');
    char right[700], where[64] = "";
    if (a->w->cur && a->w->cur->ok)
        snprintf(where, sizeof where, "Ln %d, Col %d%s   ", a->w->cur->ed.cur.line + 1,
                 ed_vis_col(&a->w->cur->ed, a->w->cur->ed.cur.line, a->w->cur->ed.cur.col) + 1, ed_modified(&a->w->cur->ed) ? "   unsaved" : "");
    snprintf(right, sizeof right, "%s%s   %s", where, a->w->doc_rel ? a->w->doc_rel : "", pf ? pf + 1 : a->w->proj.file);
    hxu_unit w = text_width(a->sans, HXU_DP(12), right);
    if (HXU_DP(10) + left + HXU_DP(24) + w < b.w)       /* only where it fits */
        hxu_draw_text(c, a->sans, HXU_DP(12), b.w - w - HXU_DP(10), base, right, -1, C_FAINT);
}

/* ---- the configuration -------------------------------------------------------------- */

void app_set_config(app *a, const char *cfg) {
    if (!proj_config(&a->w->proj, cfg)) { app_status(a, DIAG_ERROR, "%s has no config '%s'", a->w->proj.name, cfg); return; }
    snprintf(a->w->config, sizeof a->w->config, "%s", cfg);
    app_status(a, DIAG_NONE, "config: %s", app_cfg_label(a));
    chrome_refresh(a);
    if (a->cfg_btn) hxu_invalidate(a->cfg_btn);
    if (a->status) hxu_invalidate(a->status);
}

const char *app_cfg_label(app *a) {
    static char s[200];
    if (a->w->proj.target) snprintf(s, sizeof s, "%s/%s", a->w->proj.target, a->w->config);
    else snprintf(s, sizeof s, "%s", a->w->config);
    return s;
}

/* The project again, as another variant: what's built, the tree and the debugger's program follow. */
int app_set_target(app *a, const char *target) {
    project np;
    char err[1024];
    if (proj_load_target(a->w->proj.file, target, &np, err, sizeof err)) { app_status(a, DIAG_ERROR, "%s", err); return -1; }
    project *p = &a->w->proj;                          /* root, file and name stay the same strings: others hold them */
    free(np.root); np.root = p->root; p->root = NULL;
    free(np.file); np.file = p->file; p->file = NULL;
    if (!strcmp(np.name, p->name)) { free(np.name); np.name = p->name; p->name = NULL; }
    proj_free(p);
    *p = np;
    if (!proj_config(p, a->w->config)) snprintf(a->w->config, sizeof a->w->config, "debug");
    fnode *t = ftree_scan(p, a->w->tree);
    ftree_free(a->w->tree);
    a->w->tree = t;
    tree_refresh(a);
    browser_refresh(a);
    app_status(a, DIAG_NONE, "target: %s (build to bring clangd and the debugger up to date)", app_cfg_label(a));
    chrome_refresh(a);
    if (a->status) hxu_invalidate(a->status);
    return 0;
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
        if (s == a->bsplit) {                          /* between the explorer and the browser */
            hxu_unit h = hxu_bounds(a->tree_pane).h;
            a->ex_h = p->gy - TOP_H - SPLIT / 2;
            if (a->ex_h > h - HXU_DP(80)) a->ex_h = h - HXU_DP(80);
            if (a->ex_h < HXU_DP(80)) a->ex_h = HXU_DP(80);
        } else if (s == a->dsplit) {
            a->dbg_w = root.w - p->gx - SPLIT / 2;
            if (a->dbg_w < HXU_DP(160)) a->dbg_w = HXU_DP(160);
            if (a->dbg_w > root.w - a->tree_w - HXU_DP(200)) a->dbg_w = root.w - a->tree_w - HXU_DP(200);
        } else if (vertical) {
            a->tree_w = p->gx - SPLIT / 2;
            if (a->tree_w < HXU_DP(120)) a->tree_w = HXU_DP(120);
            if (a->tree_w > root.w - HXU_DP(200) - (a->w->dbg_shown ? a->dbg_w : 0)) a->tree_w = root.w - HXU_DP(200) - (a->w->dbg_shown ? a->dbg_w : 0);
        } else {
            a->out_h = root.h - STATUS_H - p->gy - SPLIT / 2;
            if (a->out_h < HXU_DP(60)) a->out_h = HXU_DP(60);
            if (a->out_h > root.h - TOP_H - STATUS_H - HXU_DP(100)) a->out_h = root.h - TOP_H - STATUS_H - HXU_DP(100);
        }
        app_relayout(a);
        return 1;
    }
    }
    return 0;
}

void app_relayout(app *a) {
    hxu_unit tw = a->tree_w, oh = a->out_h, dw = a->w->dbg_shown ? a->dbg_w : 0, rw = dw ? dw + SPLIT : 0;
    hxu_set_anchor(a->tree_pane, (hxu_anchor){ 0, 0, 0, 65536 }, 0, TOP_H, tw, -STATUS_H);
    hxu_set_anchor(a->vsplit, (hxu_anchor){ 0, 0, 0, 65536 }, tw, TOP_H, tw + SPLIT, -STATUS_H);
    hxu_set_anchor(a->code_pane, HXU_STRETCH, tw + SPLIT, TOP_H, -rw, -(STATUS_H + oh + SPLIT));
    hxu_set_anchor(a->hsplit, (hxu_anchor){ 0, 65536, 65536, 65536 }, tw + SPLIT, -(STATUS_H + oh + SPLIT), -rw, -(STATUS_H + oh));
    hxu_set_anchor(a->out_pane, (hxu_anchor){ 0, 65536, 65536, 65536 }, tw + SPLIT, -(STATUS_H + oh), -rw, -STATUS_H);
    hxu_set_anchor(a->dsplit, (hxu_anchor){ 65536, 0, 65536, 65536 }, -rw, TOP_H, -dw, -STATUS_H);   /* nothing wide when hidden */
    hxu_set_anchor(a->dbg_pane, (hxu_anchor){ 65536, 0, 65536, 65536 }, -dw, TOP_H, 0, -STATUS_H);
    /* the left pane: the explorer, a splitter, the browser */
    hxu_rect root = hxu_bounds(hxu_root(a->ui));
    hxu_unit lh = root.h - TOP_H - STATUS_H;
    if (a->ex_h <= 0) a->ex_h = lh * 9 / 20;
    if (a->ex_h > lh - HXU_DP(80)) a->ex_h = lh - HXU_DP(80);
    if (a->ex_h < HXU_DP(80)) a->ex_h = HXU_DP(80);
    hxu_unit e = a->ex_h;
    hxu_set_anchor(a->proj_head, (hxu_anchor){ 0, 0, 65536, 0 }, 0, 0, 0, PANE_HEAD_H);
    hxu_set_anchor(a->tree_body, (hxu_anchor){ 0, 0, 65536, 0 }, 0, PANE_HEAD_H, 0, e);
    hxu_set_anchor(a->bsplit, (hxu_anchor){ 0, 0, 65536, 0 }, 0, e, 0, e + SPLIT);
    hxu_set_anchor(a->bro_head, (hxu_anchor){ 0, 0, 65536, 0 }, 0, e + SPLIT, 0, e + SPLIT + PANE_HEAD_H);
    hxu_set_anchor(a->bro_body, HXU_STRETCH, 0, e + SPLIT + PANE_HEAD_H, 0, 0);
}

/* ---- files ---------------------------------------------------------------------------------- */

void app_open(app *a, const char *rel, int line) {
    /* a path the compiler gave in full, inside the project: the project's name for it */
    size_t rn = strlen(a->w->proj.root);
    if (rel[0] == '/' && !strncmp(rel, a->w->proj.root, rn) && rel[rn] == '/') rel += rn + 1;
    doc *d = doc_open(a, rel);
    d->used = ++a->w->use_clock;
    a->w->cur = d;
    a->w->doc_rel = d->rel;
    free(a->w->selected);
    a->w->selected = xstrdup(rel);
    ftree_reveal(a->w->tree, rel);
    tree_refresh(a);
    d->mark_line = line;
    if (line > 0 && d->ok) {
        ed_set_cursor(&d->ed, (epos){ line - 1, 0 }, 0);
        ed_move(&d->ed, M_HOME, 0);                     /* at the line's first word */
        code_scroll_to_line(a, line);
    }
    hxu_focus(a->code_body);
    code_changed(a);
    tabs_reveal(a);
    char *title = xprintf("%s%s - %s - hxide", ed_modified(&d->ed) ? "* " : "", rel, a->w->proj.name);
    hxu_window_title(a->ui, title);
    free(title);
}

void app_toggle_exclude(app *a, const char *rel) {
    if (a->w->proj.cargo) { app_status(a, DIAG_NOTE, "cargo decides what's built: see Cargo.toml"); return; }
    int now = proj_classify(&a->w->proj, rel);
    char err[512] = "";
    if (proj_set_excluded(&a->w->proj, rel, now != FILE_EXCLUDED, err, sizeof err)) {
        app_status(a, DIAG_ERROR, "%s", err);
        if (!a->w->proj.file) { fprintf(stderr, "hxide: %s\n", err); hxu_quit(a->ui, 1); }
        return;
    }
    ftree_classify(a->w->tree, &a->w->proj);
    tree_refresh(a);
    int k = proj_classify(&a->w->proj, rel);
    app_status(a, DIAG_NONE, "%s is %s", rel, k == FILE_EXCLUDED ? "excluded" : k == FILE_TEST ? "built as a test" : "built");
}

/* ---- builds in the background -------------------------------------------------------------- */
/* The child is this same program's command line (`hxide -p PROJECT build debug`), in
   its own process group so Stop ends the compilers too. A thread reads what it
   says and posts once to the UI thread, which takes everything read so far. */

static void drain(hxu *ui, void *arg);

static void *reader(void *arg) {                     /* its own project's: not the shown one's */
    ws *w = arg;
    char chunk[8192];
    for (;;) {
        ssize_t n = read(w->out_fd, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        pthread_mutex_lock(&w->mtx);
        if (n > 0) buf_add(&w->pending, chunk, (size_t)n);
        else {
            int st = 0;
            while (waitpid(w->pid, &st, 0) < 0 && errno == EINTR) { }
            w->exit_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
            w->eof = 1;
        }
        int post = !w->posted;
        w->posted = 1;
        pthread_mutex_unlock(&w->mtx);
        if (post) while (hxu_post(w->a->ui, drain, w) < 0) usleep(1000);
        if (n <= 0) break;
    }
    return NULL;
}

static void drain_in(app *a);

static void drain(hxu *ui, void *arg) {
    (void)ui;
    ws *w = arg;
    ws *was = ws_enter(w->a, w);
    drain_in(w->a);
    ws_leave(w->a, was);
}

static void drain_in(app *a) {
    pthread_mutex_lock(&a->w->mtx);
    buf_add(&a->w->partial, a->w->pending.s ? a->w->pending.s : "", a->w->pending.n);
    a->w->pending.n = 0;
    int eof = a->w->eof, status = a->w->exit_status;
    a->w->posted = 0;
    pthread_mutex_unlock(&a->w->mtx);
    char *s = a->w->partial.s, *nl;
    while (s && (nl = strchr(s, '\n'))) { *nl = 0; out_add(a, s); s = nl + 1; }
    size_t rest = s ? strlen(s) : 0;
    if (rest && eof) { out_add(a, s); rest = 0; }
    if (s && s != a->w->partial.s) memmove(a->w->partial.s, s, rest + 1);
    a->w->partial.n = rest;
    if (!eof) return;

    pthread_join(a->w->reader, NULL);
    close(a->w->out_fd);
    int errors = 0, warnings = 0;                       /* each place once: a failure is shown more than once */
    for (int i = 0; i < a->w->nout; i++) {
        const diag *d = &a->w->out[i].d;
        int bad = d->kind == DIAG_ERROR || d->kind == DIAG_FAIL, warn = d->kind == DIAG_WARNING;
        if (!bad && !warn) continue;
        int seen = 0;
        for (int j = 0; j < i && !seen && d->line; j++)
            seen = a->w->out[j].d.line == d->line && !strcmp(a->w->out[j].d.file, d->file) &&
                   (a->w->out[j].d.kind == DIAG_WARNING) == warn;
        if (seen) continue;
        errors += bad;
        warnings += warn;
    }
    const char *what = a->w->running;
    int tp = -1, tf = 0, tc = 0, ts = 0, tb = 0;        /* a test run's own count says it best (hxci's adds blocked) */
    for (int i = a->w->nout - 1; i >= 0 && tp < 0; i--)
        if (sscanf(a->w->out[i].text, "%d passed, %d failed, %d crashed, %d skipped, %d blocked", &tp, &tf, &tc, &ts, &tb) < 4) tp = -1;
    if (tp >= 0 && status > 0 && status < 128 && (tf || tc || tb)) {
        char blocked[48] = "";
        if (tb) snprintf(blocked, sizeof blocked, ", %d blocked", tb);
        app_status(a, DIAG_ERROR, "%s %s: %d failed%s%s, %d passed", what, app_cfg_label(a), tf + tc, tc ? " or crashed" : "", blocked, tp);
    }
    else if (status == 0 && !strcmp(what, "dist")) {
        int made = 0;
        for (int i = 0; i < a->w->nout; i++) made += starts_with(a->w->out[i].text, "package ");
        app_status(a, DIAG_OK, "%d package%s made in dist/packages", made, made == 1 ? "" : "s");
    }
    else if (status == 0 && !strcmp(what, "keil")) {        /* "wrote /x/y.uvprojx: a, b (debug's flags)" */
        const char *said = NULL;
        for (int i = 0; i < a->w->nout && !said; i++)
            if (starts_with(a->w->out[i].text, "wrote ") || starts_with(a->w->out[i].text, "updated ")) said = a->w->out[i].text;
        const char *slash = said ? strrchr(said, '/') : NULL;
        if (said && slash) app_status(a, DIAG_OK, "%.*s %s", (int)strcspn(said, " "), said, slash + 1);
        else app_status(a, DIAG_OK, "keil: done");
    }
    else if (status == 0) app_status(a, warnings ? DIAG_WARNING : DIAG_OK, "%s %s: done%s", what, app_cfg_label(a), warnings ? " (with warnings)" : "");
    else if (status >= 128) app_status(a, DIAG_ERROR, "%s %s: stopped", what, app_cfg_label(a));
    else app_status(a, DIAG_ERROR, "%s %s: failed (%d error%s)", what, app_cfg_label(a), errors, errors == 1 ? "" : "s");
    out_add(a, "");
    free(a->w->running);
    a->w->running = NULL;
    a->w->pid = 0;
    a->w->eof = 0;
    chrome_refresh(a);
    fnode *t = ftree_scan(&a->w->proj, a->w->tree);           /* files may have come or gone */
    ftree_free(a->w->tree);
    a->w->tree = t;
    tree_refresh(a);
    browser_refresh(a);
    projects_changed(a);
    debug_built(a, status == 0);
}

void app_run(app *a, const char *cmd) {
    if (a->w->running) { app_status(a, DIAG_WARNING, "%s is still running (Esc stops it)", a->w->running); return; }
    if (strcmp(cmd, "clean") && docs_save_all(a) < 0) return;   /* what's built is what's on screen */
    int all = a->w->all_targets && a->w->proj.targets.n;   /* every variant, this once */
    a->w->all_targets = 0;
    const char *argv[12];
    int n = 0;
    argv[n++] = "hxide"; argv[n++] = "-p"; argv[n++] = a->w->proj.file; argv[n++] = cmd;
    argv[n++] = !strcmp(cmd, "dist") ? "release" : a->w->config;   /* what's handed out is a release build */
    if (all) argv[n++] = "--all-targets";
    else if (a->w->proj.target) { argv[n++] = "-t"; argv[n++] = a->w->proj.target; }
    argv[n] = NULL;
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
        execv("/proc/self/exe", (char *const *)argv);
        fprintf(stderr, "hxide: can't run itself: %s\n", strerror(errno));
        _exit(127);
    }
    setpgid(pid, pid);
    close(fd[1]);
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    a->w->pid = pid;
    a->w->out_fd = fd[0];
    a->w->running = xstrdup(cmd);
    out_clear(a);
    buf line = { 0 };
    buf_adds(&line, "$");
    for (int i = 0; i < n; i++) if (i != 1 && i != 2) buf_addf(&line, " %s", argv[i]);
    out_add(a, line.s);
    buf_free(&line);
    app_status(a, DIAG_NONE, "%s %s...", cmd, all ? "every target" : app_cfg_label(a));
    chrome_refresh(a);
    if (pthread_create(&a->w->reader, NULL, reader, a->w)) {
        kill(-pid, SIGKILL);
        app_status(a, DIAG_ERROR, "can't start a thread");
    }
}

void app_stop(app *a) {
    if (a->w->running && a->w->pid > 0) kill(-a->w->pid, SIGTERM);
}

/* ---- keys ------------------------------------------------------------------------------------ */

/* quitting with unsaved files: the first try says so, the second quits */
static int may_quit(app *a) {
    int n = 0;
    for (int i = 0; i < a->nprojs; i++) { ws *was = ws_enter(a, a->projs[i]); n += docs_modified(a); ws_leave(a, was); }
    if (!n || a->close_warned) return 1;
    a->close_warned = 1;
    app_status(a, DIAG_WARNING, "%d file%s not saved: Ctrl+Shift+S saves all; close again to quit without saving", n, n == 1 ? "" : "s");
    return 0;
}

void app_quit(app *a) { if (may_quit(a)) hxu_quit(a->ui, 0); }

static int root_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->type == HXU_EV_WAKE) {
        uint64_t t = *(uint64_t *)e->data;
        caret_wake(a, t);
        for (int i = 0; i < a->nprojs; i++) { ws *was = ws_enter(a, a->projs[i]); lang_tick(a, t); ws_leave(a, was); }
        chrome_tick(a, t);
        return 1;
    }
    if (e->type == HXU_EV_CLOSE) { if (!may_quit(a)) return 1; return 0; }   /* unhandled: quit */
    if (e->type != HXU_EV_KEY_DOWN || e->phase == HXU_PHASE_CAPTURE) return 0;
    hxu_key *k = e->data;
    int shift = (k->mods & HXU_MOD_SHIFT) != 0;
    if (chrome_key(a, k)) return 1;
    if (k->key == HXU_KEY_F1 + 2) {                     /* F3, Shift+F3: the next and previous match */
        if (!a->find_open) find_show(a, 0);
        else {
            char *needle = ed_text(&a->find.ed, NULL);
            if (*needle && a->w->cur && a->w->cur->ok) { ed_find(&a->w->cur->ed, needle, a->find_flags | (shift ? FIND_BACK : 0)); code_changed(a); }
            free(needle);
            hxu_invalidate(a->find_bar);
        }
        return 1;
    }
    if (k->key == HXU_KEY_ESCAPE && a->find_open && !a->w->running) { find_hide(a); return 1; }
    if (k->key == HXU_KEY_ESCAPE && a->w->running) { app_stop(a); return 1; }
    if (k->key == HXU_KEY_F1 + 3 || (k->key == HXU_KEY_F1 + 7 && !(k->mods & HXU_MOD_CTRL))) {   /* F4 / F8: the next error */
        for (int i = 0; i < a->w->nout; i++) {
            int at = (a->out_hover + 1 + i) % a->w->nout;
            if (a->w->out[at].d.line > 0 && (a->w->out[at].d.kind == DIAG_ERROR || a->w->out[at].d.kind == DIAG_FAIL)) {
                a->out_hover = at;
                app_open(a, a->w->out[at].d.file, a->w->out[at].d.line);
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
    const char *open_rel = NULL, *run = NULL, *replay = NULL, *config = "debug", *target = NULL;
    strv breaks = { 0 }, watches = { 0 }, more = { 0 };
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--open") && i + 1 < argc) open_rel = argv[++i];
        else if (!strcmp(argv[i], "--run") && i + 1 < argc) run = argv[++i];
        else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) a->shot = argv[++i];
        else if (!strcmp(argv[i], "--replay") && i + 1 < argc) replay = argv[++i];
        else if (!strcmp(argv[i], "--break") && i + 1 < argc) sv_push(&breaks, argv[++i]);
        else if (!strcmp(argv[i], "--watch") && i + 1 < argc) sv_push(&watches, argv[++i]);
        else if (!strcmp(argv[i], "--project") && i + 1 < argc) sv_push(&more, argv[++i]);
        else if ((!strcmp(argv[i], "-t") || !strcmp(argv[i], "--target")) && i + 1 < argc) target = argv[++i];
        else if (argv[i][0] != '-') config = argv[i];
        else { fprintf(stderr, "hxide: unknown option '%s'\n", argv[i]); free(a); return 2; }
    }
    signal(SIGPIPE, SIG_IGN);
    char err[1024];
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, ".");
    for (int i = -1; i < more.n; i++) {                  /* the project, then any more (each a tab) */
        char *path = i < 0 ? xstrdup(project_path) : more.v[i][0] == '/' ? xstrdup(more.v[i]) : xprintf("%s/%s", cwd, more.v[i]);
        if (chdir(cwd)) { }
        ws *w = ws_open(a, path, err, sizeof err);
        free(path);
        if (!w) { fprintf(stderr, "hxide: %s\n", err); projects_free(a); free(a); sv_free(&more); return 2; }
        if (i < 0 && target) {                           /* the first project, as that target */
            ws *was = ws_enter(a, w);
            app_set_target(a, target);
            int ok = w->proj.target && !strcmp(w->proj.target, target);
            ws_leave(a, was);
            if (!ok) { fprintf(stderr, "hxide: %s\n", a->status_text); projects_free(a); free(a); sv_free(&more); return 2; }
        }
        if (proj_config(&w->proj, config)) snprintf(w->config, sizeof w->config, "%s", config);
        else if (i < 0 && strcmp(config, "debug")) { fprintf(stderr, "hxide: %s has no config '%s'\n", w->proj.name, config); projects_free(a); free(a); sv_free(&more); return 2; }
    }
    sv_free(&more);
    a->vis = a->w = a->projs[0];
    if (chdir(a->w->proj.root)) { perror(a->w->proj.root); return 2; }
    char *title = xprintf("%s - hxide", a->w->proj.name);
    a->ui = hxu_open(&(hxu_desc){ .title = title, .width = HXU_DP(1200), .height = HXU_DP(780),
                                  .background = C_BG, .glyph_atlas = 2048 });
    free(title);
    if (!a->ui) { fprintf(stderr, "hxide: can't open a window (no display?)\n"); projects_free(a); free(a); return 2; }
    if (fonts(a)) { hxu_close(a->ui); return 2; }

    a->tree_w = HXU_DP(260);
    a->out_h = HXU_DP(220);
    a->dbg_w = HXU_DP(340);
    hxu_surface *root = hxu_root(a->ui);
    hxu_set_user(root, a);
    hxu_set_handler(root, root_on);
    chrome_build(a);
    projects_build(a);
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
    a->bsplit = hxu_surface_new(a->tree_pane, &(hxu_surface_desc){ .name = "bsplit", .draw = split_draw, .on = split_on, .user = a });
    browser_build(a, a->tree_pane);
    code_build(a, a->code_pane);
    out_build(a, a->out_pane);
    dview_build(a, a->dbg_pane);
    dialog_build(a);
    options_build(a);
    hxu_raise(a->scrim);                                 /* menus and dialogs over everything */
    hxu_raise(a->dlg_scrim);
    hxu_raise(a->tip);
    app_relayout(a);
    strv srcs = { 0 }, tests = { 0 };
    proj_scan(&a->w->proj, &srcs, &tests, NULL);
    app_status(a, DIAG_NONE, "%s: %d sources, %d tests", a->w->proj.name, srcs.n + a->w->proj.extern_src.n, tests.n);
    sv_free(&srcs); sv_free(&tests);
    for (int i = 0; i < 2; i++) hxu_step(a->ui, 0);      /* laid out before scrolling to anything */
    if (open_rel) {
        char *r = xstrdup(open_rel), *colon = strrchr(r, ':');
        int line = 0;
        if (colon && colon[1] >= '0' && colon[1] <= '9') { *colon = 0; line = atoi(colon + 1); }
        app_open(a, r, line);
        free(r);
    }
    for (int i = 0; i < a->nprojs; i++) { ws *was = ws_enter(a, a->projs[i]); lang_start(a); ws_leave(a, was); }
    project_show(a, a->vis);
    for (int i = 0; i < breaks.n; i++) {                 /* FILE:LINE */
        char *colon = strrchr(breaks.v[i], ':');
        if (!colon) continue;
        *colon = 0;
        char *path = doc_real_path(a, breaks.v[i]);
        if (dbg_bp_find(&a->w->dbg, path, atoi(colon + 1)) < 0) dbg_bp_toggle(&a->w->dbg, path, atoi(colon + 1));
        free(path);
    }
    for (int i = 0; i < watches.n; i++) dbg_watch_add(&a->w->dbg, watches.v[i]);
    if (watches.n) { a->w->dbg_shown = 1; app_relayout(a); }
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
            int busy = hxu_replaying(a->ui) || a->tip_due;
            for (int i = 0; i < a->nprojs; i++) {         /* every project, shown or not */
                ws *w = a->projs[i], *was = ws_enter(a, w);
                busy |= w->running || debug_busy(a) ||
                        (w->lsp && lsp_alive(w->lsp) && (!lsp_ready(w->lsp) || w->comp_waiting || w->def_id || w->sync_due));
                ws_leave(a, was);
            }
            idle = busy ? 0 : idle + 1;
            hxu_wake_at(a->ui, hxu_time_us(a->ui) + 20000);
            hxu_step(a->ui, 1);
        }
        rc = shot(a) ? 1 : 0;
        if (replay && hxu_replay_missed(a->ui)) { fprintf(stderr, "hxide: the replay missed %d surfaces\n", hxu_replay_missed(a->ui)); rc = 1; }
    } else {
        rc = hxu_run(a->ui);
    }
    projects_free(a);                                    /* builds, clangd and debuggers stop; sessions saved */
    browser_free(a);
    dialog_free(a);
    options_free(a);
    chrome_free(a);
    ed_free(&a->find.ed); ed_free(&a->repl.ed); ed_free(&a->watch.ed);
    if (a->sans != a->mono) hxu_font_free(a->sans);
    hxu_font_free(a->mono);
    hxu_close(a->ui);
    free(a->mono_ttf); free(a->sans_ttf);
    free(a);
    return rc;
}
