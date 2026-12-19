/* dialogs.c -- boxes over the window that ask for something.
 *
 *   browse    a path to type, and the folder it's in listed below, narrowed to
 *             what starts with what you've typed after the last slash: Open
 *             File, New File, New Folder. Up and Down pick, Tab completes,
 *             Enter opens a folder or does the job; Backspace past a slash goes
 *             up. Shift+Delete, or the bin on a row, moves it to the trash.
 *   goto      the project's files, narrowed as you type (Ctrl+P)
 *   confirm   a question with a yes and a no
 *
 * One is open at a time, over a dimmed window; a click outside it or Esc
 * closes it.
 */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ui.h"
#include "fileops.h"

#include <ctype.h>
#include <stdarg.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DLG_W    HXU_DP(640)
#define TITLE_H  HXU_DP(28)
#define FIELD_H  HXU_DP(30)
#define MSG_H    HXU_DP(22)
#define BTNS_H   HXU_DP(40)
#define MAX_SHOW 14

enum { DLG_NONE, DLG_PROMPT, DLG_GOTO, DLG_BROWSE, DLG_CONFIRM };

typedef struct { char *name; int dir; } entry;

static struct {
    int     kind, mode;                 /* mode: BROWSE_* */
    field   f;
    hxu_surface *prev_focus;
    char    title[200], msg[400];
    int     msg_bad;
    void  (*done)(app *a, const char *text);
    void  (*yes)(app *a);
    const char *yes_label;
    /* the list: files (goto) or a folder's entries (browse) */
    strv    all;
    entry  *ents;
    int     nents;
    char   *dir;                        /* the folder listed, ending in / */
    int    *shown, nshown, *scores;
    int     sel, top, hover, confirm;   /* confirm: the entry about to go to the trash, -1 none */
    uint64_t last_click;
    int     last_row;
    int     btn_hover;                  /* 1 the main button, 2 cancel, 3.. the places */
} D = { .confirm = -1, .hover = -1 };

static int shown_rows(void) { return D.nshown < MAX_SHOW ? D.nshown : MAX_SHOW; }
static int has_list(void) { return D.kind == DLG_GOTO || D.kind == DLG_BROWSE; }
static int has_field(void) { return D.kind != DLG_CONFIRM; }

static hxu_unit list_top(void) { return TITLE_H + (has_field() ? FIELD_H + HXU_DP(6) : 0) + (D.msg[0] ? MSG_H : HXU_DP(4)); }
static hxu_unit list_h(app *a) { return has_list() ? (shown_rows() ? shown_rows() : 1) * a->row_h + HXU_DP(6) : 0; }
static int has_buttons(void) { return D.kind == DLG_BROWSE || D.kind == DLG_CONFIRM || D.kind == DLG_PROMPT; }

static void place(app *a) {
    hxu_unit h = list_top() + list_h(a) + (has_buttons() ? BTNS_H : HXU_DP(8));
    hxu_unit top = TOP_H + HXU_DP(10);
    hxu_set_anchor(a->dlg_box, (hxu_anchor){ 32768, 0, 32768, 0 }, -DLG_W / 2, top, DLG_W / 2, top + h);
    if (has_field()) hxu_set_anchor(a->dlg_input, (hxu_anchor){ 0, 0, 65536, 0 }, HXU_DP(10), TITLE_H, -HXU_DP(10), TITLE_H + FIELD_H);
    else hxu_set_anchor(a->dlg_input, HXU_PIN(0, 0), -HXU_DP(10), -HXU_DP(10), -HXU_DP(9), -HXU_DP(9));
    hxu_invalidate(a->dlg_box);
}

static void say(app *a, int bad, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void say(app *a, int bad, const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    vsnprintf(D.msg, sizeof D.msg, fmt, v);
    va_end(v);
    D.msg_bad = bad;
    place(a);
}

static void free_list(void) {
    sv_free(&D.all);
    for (int i = 0; i < D.nents; i++) free(D.ents[i].name);
    free(D.ents); D.ents = NULL; D.nents = 0;
    free(D.shown); D.shown = NULL;
    free(D.scores); D.scores = NULL;
    D.nshown = 0;
    free(D.dir); D.dir = NULL;
}

static void dlg_close(app *a) {
    if (D.kind == DLG_NONE) return;
    D.kind = DLG_NONE;
    hxu_set_flags(a->dlg_scrim, HXU_HIDDEN, 0);
    free_list();
    hxu_focus(D.prev_focus ? D.prev_focus : a->code_body);
}

static void set_text(app *a, const char *text) {
    ed_free(&D.f.ed);
    ed_init(&D.f.ed);
    const char *home = getenv("HOME");
    size_t hn = home ? strlen(home) : 0;
    if (text && hn > 1 && !strncmp(text, home, hn) && text[hn] == '/') {   /* ~/... */
        ed_insert(&D.f.ed, "~", 1);
        text += hn;
    }
    if (text && *text) ed_insert(&D.f.ed, text, strlen(text));
    hxu_unit room = DLG_W - HXU_DP(20) - HXU_DP(12), x = ed_vis_col(&D.f.ed, 0, D.f.ed.cur.col) * a->char_w;
    D.f.x = x > room ? x - room : 0;                  /* the end, where you type, in view */
    if (D.f.changed) D.f.changed(a, &D.f);
    hxu_invalidate(a->dlg_input);
}

static void dlg_show(app *a, int kind, const char *title, const char *hint) {
    menu_close(a);
    if (D.kind == DLG_NONE) D.prev_focus = hxu_focused(a->ui);
    free_list();
    D.kind = kind;
    snprintf(D.title, sizeof D.title, "%s", title);
    D.msg[0] = 0;
    D.sel = -1; D.top = 0; D.hover = -1; D.confirm = -1; D.btn_hover = 0;
    D.f.hint = hint;
    place(a);
    hxu_set_flags(a->dlg_scrim, 0, HXU_HIDDEN);
    hxu_raise(a->dlg_scrim);
    hxu_focus(has_field() ? a->dlg_input : a->dlg_box);
    caret_kick(a);
}

/* ---- matching ------------------------------------------------------------------------------- */

static int has_ci(const char *s, const char *q) {   /* q is lower case */
    for (; *s; s++) {
        int k = 0;
        while (q[k] && tolower((unsigned char)s[k]) == q[k]) k++;
        if (!q[k]) return 1;
    }
    return 0;
}

static int in_order(const char *s, const char *q) {  /* every letter of q, in order */
    for (; *s && *q; s++) if (tolower((unsigned char)*s) == *q) q++;
    return !*q;
}

static int score(const char *path, const char *q) {
    if (!*q) return 1;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!strncasecmp(base, q, strlen(q))) return 4;
    if (has_ci(base, q)) return 3;
    if (has_ci(path, q)) return 2;
    return in_order(path, q) ? 1 : 0;
}

static int by_score(const void *x, const void *y) {
    const int *i = x, *j = y;
    if (D.scores[*i] != D.scores[*j]) return D.scores[*j] - D.scores[*i];
    size_t li = strlen(D.all.v[*i]), lj = strlen(D.all.v[*j]);
    return li < lj ? -1 : li > lj;
}

/* ---- goto: the project's files ------------------------------------------------------------- */

static void walk(const char *dir, const char *rel, strv *out) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    strv names = { 0 };
    while ((e = readdir(d))) if (e->d_name[0] != '.') sv_push(&names, e->d_name);
    closedir(d);
    sv_sort(&names);
    for (int i = 0; i < names.n && out->n < 20000; i++) {
        char *r = *rel ? xprintf("%s/%s", rel, names.v[i]) : xstrdup(names.v[i]);
        if (!*rel && (!strcmp(r, "build") || !strcmp(r, "dist"))) { free(r); continue; }
        char *full = xprintf("%s/%s", dir, names.v[i]);
        struct stat st;
        if (!lstat(full, &st)) {
            if (S_ISDIR(st.st_mode)) walk(full, r, out);
            else if (S_ISREG(st.st_mode)) sv_push(out, r);
        }
        free(full);
        free(r);
    }
    sv_sort(&names);
    sv_free(&names);
}

static void goto_filter(app *a) {
    char *t = ed_text(&D.f.ed, NULL);
    for (char *p = t; *p; p++) *p = (char)tolower((unsigned char)*p);
    D.nshown = 0;
    for (int i = 0; i < D.all.n; i++) {
        D.scores[i] = score(D.all.v[i], t);
        if (D.scores[i]) D.shown[D.nshown++] = i;
    }
    qsort(D.shown, (size_t)D.nshown, sizeof *D.shown, by_score);
    D.sel = D.nshown ? 0 : -1;
    D.top = 0;
    free(t);
    place(a);
}

/* ---- browse: a folder ---------------------------------------------------------------------- */

static char *expand(const char *t) {                 /* ~ is home */
    const char *home = getenv("HOME");
    if (t[0] == '~' && (t[1] == '/' || !t[1]) && home) return xprintf("%s%s", home, t + 1);
    return xstrdup(t);
}

static int by_name(const void *x, const void *y) {
    const entry *p = x, *q = y;
    if (p->dir != q->dir) return q->dir - p->dir;    /* folders first */
    if (!strcmp(p->name, "..")) return -1;
    if (!strcmp(q->name, "..")) return 1;
    int c = strcasecmp(p->name, q->name);
    return c ? c : strcmp(p->name, q->name);
}

static void read_dir(const char *dir) {
    for (int i = 0; i < D.nents; i++) free(D.ents[i].name);
    D.nents = 0;
    free(D.ents);
    D.ents = NULL;
    free(D.shown);
    D.shown = NULL;
    free(D.dir);
    D.dir = xstrdup(dir);
    DIR *d = opendir(dir);
    if (!d) return;
    int cap = 64;
    D.ents = xmalloc(sizeof *D.ents * (size_t)cap);
    if (strcmp(dir, "/")) D.ents[D.nents++] = (entry){ xstrdup(".."), 1 };
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (D.nents == cap) { cap *= 2; D.ents = xrealloc(D.ents, sizeof *D.ents * (size_t)cap); }
        char *full = xprintf("%s%s", dir, e->d_name);
        struct stat st;
        int isdir = !stat(full, &st) && S_ISDIR(st.st_mode);   /* a link to a folder is a folder */
        free(full);
        D.ents[D.nents++] = (entry){ xstrdup(e->d_name), isdir };
    }
    closedir(d);
    qsort(D.ents, (size_t)D.nents, sizeof *D.ents, by_name);
}

/* the field's folder (up to the last slash) and what's typed after it */
static void split_field(char **dir, char **rest) {
    char *t = ed_text(&D.f.ed, NULL), *x = expand(t);
    free(t);
    char *slash = strrchr(x, '/');
    if (!slash) { *dir = xstrdup(D.dir ? D.dir : "/"); *rest = x; return; }
    *dir = xprintf("%.*s", (int)(slash - x + 1), x);
    *rest = xstrdup(slash + 1);
    free(x);
}

static void browse_filter(app *a) {
    char *dir, *rest;
    split_field(&dir, &rest);
    if (!D.dir || strcmp(dir, D.dir)) read_dir(dir);
    D.shown = xrealloc(D.shown, sizeof *D.shown * (size_t)(D.nents + 1));
    D.nshown = 0;
    for (int i = 0; i < D.nents; i++) {
        const char *n = D.ents[i].name;
        if (!strcmp(n, "..")) { if (!*rest) D.shown[D.nshown++] = i; continue; }
        if (n[0] == '.' && rest[0] != '.') continue;  /* hidden ones when you type a dot */
        if (!strncasecmp(n, rest, strlen(rest))) D.shown[D.nshown++] = i;
    }
    D.top = 0;
    D.confirm = -1;
    /* opening: the first match is picked as you type; making: only what you pick */
    D.sel = D.mode == BROWSE_OPEN && *rest && D.nshown ? 0 : -1;
    struct stat st;
    if (stat(dir, &st)) say(a, 1, "no folder %s", dir);
    else D.msg[0] = 0;
    free(dir);
    free(rest);
    place(a);
}

static void changed(app *a, field *f) {
    (void)f;
    if (D.kind == DLG_GOTO) goto_filter(a);
    else if (D.kind == DLG_BROWSE) browse_filter(a);
}

static void rescan(app *a) {
    fnode *t = ftree_scan(&a->w->proj, a->w->tree);
    ftree_free(a->w->tree);
    a->w->tree = t;
    tree_refresh(a);
}

static char *parent_of(const char *dir) {            /* "/a/b/" -> "/a/" */
    char *p = xstrdup(dir);
    size_t n = strlen(p);
    if (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *slash = strrchr(p, '/');
    if (slash) slash[1] = 0;
    return p;
}

static void open_path(app *a, const char *path) {
    char *p = xstrdup(path);
    dlg_close(a);
    app_open(a, p, 0);
    free(p);
}

static void choose(app *a, int row) {               /* Enter or a double click on a row */
    if (row < 0 || row >= D.nshown) return;
    entry *e = &D.ents[D.shown[row]];
    if (!strcmp(e->name, "..")) { char *up = parent_of(D.dir); set_text(a, up); free(up); return; }
    char *full = xprintf("%s%s%s", D.dir, e->name, e->dir ? "/" : "");
    if (e->dir) set_text(a, full);
    else if (D.mode == BROWSE_PROJECT) {
        if (ends_with(full, ".hxproj") || !strcmp(e->name, "Cargo.toml")) { dlg_close(a); project_open_path(a, full); }
        else say(a, 1, "%s isn't a project file (.hxproj or Cargo.toml)", e->name);
    }
    else if (D.mode == BROWSE_OPEN) open_path(a, full);
    else set_text(a, full);                           /* making: start from its name */
    free(full);
}

static void complete(app *a) {                      /* Tab: what's picked, or the one that matches */
    int row = D.sel >= 0 ? D.sel : D.nshown == 1 ? 0 : -1;
    if (row < 0) return;
    entry *e = &D.ents[D.shown[row]];
    if (!strcmp(e->name, "..")) return;
    char *full = xprintf("%s%s%s", D.dir, e->name, e->dir ? "/" : "");
    set_text(a, full);
    free(full);
}

/* A folder with no project file: Enter once says so, Enter again writes FOLDER.hxproj there
   (every C/C++ file in it built, as `hxide init` makes) and opens it. */
static char offered[4096];

static void new_project_in(app *a, const char *dir) {
    char *d = xstrdup(dir);
    size_t n = strlen(d);
    while (n > 1 && d[n - 1] == '/') d[--n] = 0;
    const char *slash = strrchr(d, '/');
    const char *name = slash && slash[1] ? slash + 1 : "app";
    char *file = xprintf("%s/%s.hxproj", d, name);
    if (strcmp(offered, d)) {
        snprintf(offered, sizeof offered, "%s", d);
        say(a, 0, "no project file here: Enter again makes %s.hxproj, building every C/C++ file in this folder", name);
    } else {
        char *text = proj_template(name);
        offered[0] = 0;
        if (write_file(file, text, strlen(text))) say(a, 1, "can't write %s", file);
        else { dlg_close(a); project_open_path(a, file); }
        free(text);
    }
    free(file);
    free(d);
}

static void browse_enter(app *a) {
    if (D.sel >= 0) { choose(a, D.sel); return; }
    char *t = ed_text(&D.f.ed, NULL), *path = expand(t);
    free(t);
    size_t n = strlen(path);
    struct stat st;
    int there = !stat(path, &st);
    char err[600];
    if (!n) { free(path); return; }
    if (D.mode == BROWSE_PROJECT) {
        int has = 0;                                    /* a folder with a project in it: that one */
        if (there && S_ISDIR(st.st_mode)) {
            DIR *dd = opendir(path);
            struct dirent *de;
            while (dd && (de = readdir(dd))) if (ends_with(de->d_name, ".hxproj") || !strcmp(de->d_name, "Cargo.toml")) has = 1;
            if (dd) closedir(dd);
        }
        if ((there && !S_ISDIR(st.st_mode) && (ends_with(path, ".hxproj") || ends_with(path, "/Cargo.toml"))) || has) { char *p = xstrdup(path); dlg_close(a); project_open_path(a, p); free(p); }
        else if (there && S_ISDIR(st.st_mode) && path[n - 1] != '/') { char *d = xprintf("%s/", path); set_text(a, d); free(d); }
        else if (there && S_ISDIR(st.st_mode)) new_project_in(a, path);
        else say(a, 1, "no project at %s", path);
    } else if (D.mode == BROWSE_OPEN) {
        if (there && S_ISDIR(st.st_mode)) { if (path[n - 1] != '/') { char *d = xprintf("%s/", path); set_text(a, d); free(d); } }
        else if (there) open_path(a, path);
        else say(a, 1, "no file %s", path);
    } else if (D.mode == BROWSE_NEW_FILE) {
        if (path[n - 1] == '/') say(a, 1, "type the new file's name after the folder");
        else if (there && S_ISDIR(st.st_mode)) say(a, 1, "%s is a folder", path);
        else if (there) { app_status(a, DIAG_NOTE, "%s was already there: opened it", path); open_path(a, path); }
        else if (fs_make_file(path, err, sizeof err)) say(a, 1, "%s", err);
        else { rescan(a); app_status(a, DIAG_OK, "made %s", path); open_path(a, path); }
    } else {
        while (n > 1 && path[n - 1] == '/') path[--n] = 0;
        if (fs_make_dir(path, err, sizeof err)) say(a, 1, "%s", err);
        else { rescan(a); app_status(a, DIAG_OK, "made the folder %s", path); dlg_close(a); }
    }
    free(path);
}

/* ---- the trash ------------------------------------------------------------------------------- */

/* open files in path (a file, or a folder and what's in it); -1 if one isn't saved */
static int close_docs_in(app *a, const char *path, int check_only) {
    char *real = realpath(path, NULL);
    const char *p = real ? real : path;
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') n--;
    for (int i = a->w->ndocs - 1; i >= 0; i--) {
        doc *d = a->w->docs[i];
        int inside = d->abs && !strncmp(d->abs, p, n) && (d->abs[n] == '/' || !d->abs[n]);
        if (!inside) continue;
        if (check_only) { if (ed_modified(&d->ed)) { free(real); return -1; } continue; }
        doc_close(a, d);
    }
    free(real);
    return 0;
}

int trash_path(app *a, const char *path) {
    if (close_docs_in(a, path, 1)) { app_status(a, DIAG_ERROR, "a file in %s isn't saved: save or close it first", path); return -1; }
    close_docs_in(a, path, 0);
    char err[600], *where = NULL;
    if (fs_trash(path, &where, err, sizeof err)) { app_status(a, DIAG_ERROR, "%s", err); return -1; }
    size_t rn = strlen(a->w->proj.root);
    const char *shown = !strncmp(path, a->w->proj.root, rn) && path[rn] == '/' ? path + rn + 1 : path;
    app_status(a, DIAG_OK, "moved %s to the trash (restore it from the file manager's trash)", shown);
    free(where);
    rescan(a);
    return 0;
}

static void ask_trash(app *a, int row) {
    if (row < 0 || row >= D.nshown) return;
    entry *e = &D.ents[D.shown[row]];
    if (!strcmp(e->name, "..")) return;
    D.confirm = row;
    D.sel = row;
    if (e->dir) say(a, 1, "Move the folder %s/, with everything in it, to the trash?  Enter: yes   Esc: no", e->name);
    else say(a, 1, "Move %s to the trash?  Enter: yes   Esc: no", e->name);
}

static void do_trash(app *a) {
    char *name = xstrdup(D.ents[D.shown[D.confirm]].name);
    char *full = xprintf("%s%s", D.dir, name);
    D.confirm = -1;
    if (trash_path(a, full) == 0) {
        char *dir = xstrdup(D.dir);
        free(D.dir);
        D.dir = NULL;                                  /* read it again */
        set_text(a, dir);
        say(a, 0, "moved %s to the trash", name);
        free(dir);
    } else say(a, 1, "%s", a->status_text);
    free(full);
    free(name);
}

/* ---- drawing ------------------------------------------------------------------------------- */

static const char *main_label(void) {
    if (D.kind == DLG_CONFIRM) return D.yes_label ? D.yes_label : "OK";
    if (D.kind == DLG_PROMPT) return "OK";
    if (D.confirm >= 0) return "Move to Trash";
    return D.mode == BROWSE_OPEN ? "Open" : D.mode == BROWSE_NEW_FILE ? "Create File" : D.mode == BROWSE_PROJECT ? "Open Project" : "Create Folder";
}

typedef struct { hxu_rect r; const char *label; } spot;

static int buttons(app *a, hxu_rect b, spot *out) {  /* the main one, Cancel, then the places */
    hxu_unit y = b.h - BTNS_H + HXU_DP(6), h = BTNS_H - HXU_DP(14);
    hxu_unit w1 = text_width(a->sans, a->fs, main_label()) + HXU_DP(28), w2 = text_width(a->sans, a->fs, "Cancel") + HXU_DP(28);
    out[0] = (spot){ { b.w - HXU_DP(10) - w1, y, w1, h }, main_label() };
    out[1] = (spot){ { out[0].r.x - HXU_DP(8) - w2, y, w2, h }, "Cancel" };
    if (D.kind != DLG_BROWSE) return 2;
    const char *places[] = { "Project", "Home", "/" };
    hxu_unit x = HXU_DP(10);
    for (int i = 0; i < 3; i++) {
        hxu_unit w = text_width(a->sans, HXU_DP(12), places[i]) + HXU_DP(20);
        out[2 + i] = (spot){ { x, y, w, h }, places[i] };
        x += w + HXU_DP(6);
    }
    return 5;
}

static void box_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, HXU_DP(8), 0xFF2F3135u);
    hxu_stroke(c, b, HXU_DP(8), HXU_DP(1), 0xFF4A4D52u);
    hxu_draw_text(c, a->sans, D.kind == DLG_CONFIRM ? a->fs : HXU_DP(12), HXU_DP(12), HXU_DP(19), D.title, -1,
                  D.kind == DLG_CONFIRM ? C_TEXT : C_DIM);
    if (D.msg[0]) {
        hxu_unit y = list_top() - MSG_H + HXU_DP(15);
        hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(14), y, D.msg, -1, D.msg_bad ? C_ERROR : C_OK);
    }
    if (has_list()) {
        hxu_unit y0 = list_top();
        int rows = shown_rows();
        if (!rows) hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), y0 + a->ascent + HXU_DP(2),
                                 D.kind == DLG_GOTO ? "no file matches" : "nothing here matches", -1, C_FAINT);
        for (int r = 0; r < rows; r++) {
            int i = D.top + r;
            if (i >= D.nshown) break;
            hxu_unit y = y0 + r * a->row_h, base = y + a->ascent + (a->row_h - a->ascent) / 4;
            hxu_color bg = 0xFF2F3135u;
            if (i == D.confirm) bg = 0xFF5A2A2Eu;
            else if (i == D.sel) bg = C_SEL;
            else if (i == D.hover) bg = C_HOVER;
            if (bg != 0xFF2F3135u) hxu_fill(c, (hxu_rect){ HXU_DP(6), y, b.w - HXU_DP(12), a->row_h }, HXU_DP(4), bg);
            if (D.kind == DLG_GOTO) {
                const char *path = D.all.v[D.shown[i]];
                const char *slash = strrchr(path, '/');
                hxu_unit w = hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), base, slash ? slash + 1 : path, -1, C_TEXT);
                if (slash) hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(14) + w + HXU_DP(10), base, path, (int)(slash - path), C_FAINT);
                continue;
            }
            entry *e = &D.ents[D.shown[i]];
            hxu_unit isz = HXU_DP(14);
            icon_draw(c, e->dir ? IC_FOLDER : IC_FILE, (hxu_rect){ HXU_DP(14), y + (a->row_h - isz) / 2, isz, isz },
                      e->dir ? 0xFFDDB45Au : C_DIM, bg);
            hxu_draw_text(c, a->sans, a->fs, HXU_DP(36), base, e->name, -1, e->name[0] == '.' && strcmp(e->name, "..") ? C_DIM : C_TEXT);
            if (i == D.hover && strcmp(e->name, "..")) {                        /* the bin */
                icon_draw(c, IC_TRASH, (hxu_rect){ b.w - HXU_DP(34), y + (a->row_h - isz) / 2, isz, isz }, C_DIM, bg);
            }
        }
    }
    if (has_buttons()) {
        spot sp[5];
        int n = buttons(a, b, sp);
        for (int i = 0; i < n; i++) {
            int main = i == 0, hov = D.btn_hover == i + 1;
            int red = D.confirm >= 0 || (D.kind == DLG_CONFIRM && D.yes_label && strstr(D.yes_label, "Trash"));
            hxu_color fillc = main ? (red ? (hov ? 0xFFD0434Fu : 0xFFB33A45u) : (hov ? 0xFF4A86F5u : C_ACCENT)) : hov ? C_HOVER : 0xFF3A3D42u;
            hxu_fill(c, sp[i].r, HXU_DP(5), fillc);
            hxu_unit fs = i >= 2 ? HXU_DP(12) : a->fs;
            hxu_unit w = text_width(a->sans, fs, sp[i].label);
            hxu_draw_text(c, a->sans, fs, sp[i].r.x + (sp[i].r.w - w) / 2, sp[i].r.y + (sp[i].r.h + a->ascent) / 2 - HXU_DP(1), sp[i].label, -1,
                          main ? 0xFFFFFFFFu : C_TEXT);
        }
    }
}

/* ---- input ------------------------------------------------------------------------------------ */

static void keep_sel_visible(void) {
    if (D.sel < 0) return;
    if (D.sel < D.top) D.top = D.sel;
    if (D.sel >= D.top + MAX_SHOW) D.top = D.sel - MAX_SHOW + 1;
}

static void enter(app *a) {
    if (D.kind == DLG_CONFIRM) { void (*yes)(app *) = D.yes; dlg_close(a); if (yes) yes(a); return; }
    if (D.kind == DLG_GOTO) {
        if (D.sel >= 0 && D.sel < D.nshown) { char *rel = xstrdup(D.all.v[D.shown[D.sel]]); dlg_close(a); app_open(a, rel, 0); free(rel); }
        return;
    }
    if (D.kind == DLG_BROWSE) { if (D.confirm >= 0) do_trash(a); else browse_enter(a); return; }
    char *t = ed_text(&D.f.ed, NULL);                /* a prompt */
    void (*done)(app *, const char *) = D.done;
    dlg_close(a);
    if (done) done(a, t);
    free(t);
}

static int escape(app *a) {
    if (D.confirm >= 0) { D.confirm = -1; D.msg[0] = 0; place(a); return 1; }
    dlg_close(a);
    return 1;
}

static int input_key(app *a, field *f, const hxu_key *k) {
    (void)f;
    if (k->key == HXU_KEY_ESCAPE) return escape(a);
    if (k->key == HXU_KEY_ENTER) { enter(a); return 1; }
    if (!has_list()) return 0;
    if (k->key == HXU_KEY_DOWN || k->key == HXU_KEY_UP) {
        int n = D.nshown;
        if (!n) return 1;
        if (D.sel < 0) D.sel = k->key == HXU_KEY_DOWN ? 0 : n - 1;
        else D.sel = (D.sel + (k->key == HXU_KEY_DOWN ? 1 : n - 1)) % n;
        D.confirm = -1;
        if (D.kind == DLG_BROWSE) D.msg[0] = 0;
        keep_sel_visible();
        place(a);
        return 1;
    }
    if (D.kind != DLG_BROWSE) return 0;
    if (k->key == HXU_KEY_TAB) { complete(a); return 1; }
    if (k->key == HXU_KEY_DELETE && (k->mods & HXU_MOD_SHIFT)) { ask_trash(a, D.sel); return 1; }
    return 0;
}

static int row_at(app *a, hxu_unit y) {
    hxu_unit y0 = list_top();
    if (!has_list() || y < y0) return -1;
    int r = (y - y0) / a->row_h;
    return r < shown_rows() && D.top + r < D.nshown ? D.top + r : -1;
}

static int box_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET && !(e->type == HXU_EV_KEY_DOWN && D.kind == DLG_CONFIRM)) return 0;
    if (e->type == HXU_EV_KEY_DOWN) {                 /* a confirm has no field: the box has the keys */
        hxu_key *k = e->data;
        if (k->key == HXU_KEY_ENTER) { enter(a); return 1; }
        if (k->key == HXU_KEY_ESCAPE) return escape(a);
        return 1;
    }
    if (e->type != HXU_EV_POINTER_MOVE && e->type != HXU_EV_POINTER_DOWN && e->type != HXU_EV_POINTER_UP &&
        e->type != HXU_EV_WHEEL && e->type != HXU_EV_LEAVE) return 0;   /* focus and the like carry no pointer */
    hxu_pointer *p = e->data;
    hxu_rect b = hxu_bounds(s);
    spot sp[5];
    int nb = has_buttons() ? buttons(a, b, sp) : 0, on = 0;
    for (int i = 0; i < nb; i++)
        if (p->x >= sp[i].r.x && p->x < sp[i].r.x + sp[i].r.w && p->y >= sp[i].r.y && p->y < sp[i].r.y + sp[i].r.h) on = i + 1;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: {
        int h = row_at(a, p->y);
        if (h != D.hover || on != D.btn_hover) { D.hover = h; D.btn_hover = on; hxu_invalidate(s); }
        return 1;
    }
    case HXU_EV_LEAVE: D.hover = -1; D.btn_hover = 0; hxu_invalidate(s); return 1;
    case HXU_EV_WHEEL:
        if (!has_list()) return 1;
        D.top += p->wheel_y > 0 ? 3 : -3;
        if (D.top > D.nshown - MAX_SHOW) D.top = D.nshown - MAX_SHOW;
        if (D.top < 0) D.top = 0;
        D.hover = row_at(a, p->y);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_DOWN: {
        if (on == 1) { enter(a); return 1; }
        if (on == 2) { dlg_close(a); return 1; }
        if (on >= 3) {
            const char *home = getenv("HOME");
            char *to = on == 3 ? xprintf("%s/", a->w->proj.root) : on == 4 ? xprintf("%s/", home ? home : "") : xstrdup("/");
            set_text(a, to);
            free(to);
            hxu_focus(a->dlg_input);
            return 1;
        }
        int r = row_at(a, p->y);
        if (r < 0) return 1;
        if (D.kind == DLG_BROWSE && p->x >= b.w - HXU_DP(44) && strcmp(D.ents[D.shown[r]].name, "..")) { ask_trash(a, r); return 1; }
        uint64_t now = hxu_time_us(a->ui);
        int twice = now - D.last_click < 400000 && r == D.last_row;
        D.last_click = now;
        D.last_row = r;
        D.sel = r;
        D.confirm = -1;
        if (D.kind == DLG_GOTO) { enter(a); return 1; }
        if (twice || !strcmp(D.ents[D.shown[r]].name, "..") || D.ents[D.shown[r]].dir) choose(a, r);   /* a folder: in */
        else hxu_invalidate(s);
        hxu_focus(a->dlg_input);
        return 1;
    }
    }
    return e->type == HXU_EV_POINTER_UP;
}

static int scrim_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_POINTER_DOWN) { dlg_close(a); return 1; }
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_WHEEL;
}

static void scrim_draw(hxu_surface *s, hxu_canvas *c) { hxu_fill(c, hxu_bounds(s), 0, 0x50000000u); }

/* ---- what they're for -------------------------------------------------------------------------- */

void dialog_prompt(app *a, const char *title, const char *initial, const char *hint, void (*done)(app *, const char *)) {
    D.done = done;
    dlg_show(a, DLG_PROMPT, title, hint);
    set_text(a, initial);
}

void dialog_confirm(app *a, const char *question, const char *yes_label, void (*yes)(app *)) {
    D.yes = yes;
    D.yes_label = yes_label;
    dlg_show(a, DLG_CONFIRM, question, NULL);
}

void dialog_browse(app *a, int mode) {
    static const char *const titles[] = {
        "Open a file: type a path, or pick from the list (Tab completes, Enter opens a folder)",
        "New file: pick the folder, then type the name, any extension",
        "New folder: pick where, then type its name",
        "Open a project: its .hxproj or Cargo.toml, or a folder with one in it (type the folder, then Enter)" };
    D.mode = mode;
    offered[0] = 0;
    dlg_show(a, DLG_BROWSE, titles[mode], mode == BROWSE_OPEN ? "/path/to/file" : "name");
    char *start = NULL;                              /* where the file being edited is, or the project */
    if (a->w->cur && a->w->cur->abs) {
        const char *slash = strrchr(a->w->cur->abs, '/');
        if (slash) start = xprintf("%.*s", (int)(slash - a->w->cur->abs + 1), a->w->cur->abs);
    }
    if (mode == BROWSE_PROJECT) {                    /* next to this project */
        free(start);
        const char *slash = strrchr(a->w->proj.root, '/');
        start = slash && slash != a->w->proj.root ? xprintf("%.*s/", (int)(slash - a->w->proj.root), a->w->proj.root) : xstrdup("/");
    }
    if (!start) start = xprintf("%s/", a->w->proj.root);
    set_text(a, start);
    free(start);
}

void dialog_new_file(app *a) { dialog_browse(a, BROWSE_NEW_FILE); }
void dialog_new_folder(app *a) { dialog_browse(a, BROWSE_NEW_DIR); }
void dialog_open_file(app *a) { dialog_browse(a, BROWSE_OPEN); }

void dialog_quick_open(app *a) {
    dlg_show(a, DLG_GOTO, "Go to a file in the project: type part of its name or path", "file name");
    walk(a->w->proj.root, "", &D.all);
    D.scores = xmalloc(sizeof *D.scores * (size_t)(D.all.n + 1));
    D.shown = xmalloc(sizeof *D.shown * (size_t)(D.all.n + 1));
    set_text(a, "");
}

static char *trash_target;
static void trash_current_yes(app *a) {
    if (trash_target) trash_path(a, trash_target);
    free(trash_target);
    trash_target = NULL;
}

void dialog_trash_file(app *a) {
    if (!a->w->cur || !a->w->cur->abs) return;
    free(trash_target);
    trash_target = xstrdup(a->w->cur->abs);
    char *q = xprintf("Move %s to the trash?", a->w->cur->rel);
    dialog_confirm(a, q, "Move to Trash", trash_current_yes);
    free(q);
}

int dialog_open(app *a) { (void)a; return D.kind != DLG_NONE; }

void dialog_build(app *a) {
    a->dlg_scrim = hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = "dialog", .anchor = HXU_STRETCH,
        .flags = HXU_HIDDEN, .draw = scrim_draw, .on = scrim_on, .user = a });
    a->dlg_box = hxu_surface_new(a->dlg_scrim, &(hxu_surface_desc){ .name = "box", .anchor = HXU_PIN(0, 0),
        .flags = HXU_FOCUSABLE, .draw = box_draw, .on = box_on, .user = a });
    a->dlg_input = field_new(a, &D.f, a->dlg_box, "input", 0, NULL, changed, input_key);
    place(a);
}

void dialog_free(app *a) {
    (void)a;
    free_list();
    ed_free(&D.f.ed);
    free(trash_target);
    trash_target = NULL;
}
