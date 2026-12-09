/* dialogs.c -- a box at the top of the window to type into: a name (New File)
 * or a file to open (quick open, which narrows the project's files as you type).
 * A click outside it or Esc closes it. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ui.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DLG_W    HXU_DP(560)
#define TITLE_H  HXU_DP(26)
#define FIELD_H  HXU_DP(30)
#define MAX_SHOW 12

enum { DLG_NONE, DLG_PROMPT, DLG_OPEN };

/* ---- the project's files, for quick open ------------------------------------------------ */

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
    sv_free(&names);
}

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
    size_t n = strlen(q);
    if (!strncasecmp(base, q, n)) return 4;
    if (has_ci(base, q)) return 3;
    if (has_ci(path, q)) return 2;
    return in_order(path, q) ? 1 : 0;
}

static app *sort_app;
static int by_score(const void *x, const void *y) {
    const int *i = x, *j = y;
    int si = sort_app->dlg_scores[*i], sj = sort_app->dlg_scores[*j];
    if (si != sj) return sj - si;
    size_t li = strlen(sort_app->dlg_all.v[*i]), lj = strlen(sort_app->dlg_all.v[*j]);
    return li < lj ? -1 : li > lj;
}

static void refilter(app *a) {
    char *t = ed_text(&a->dlg_field.ed, NULL);
    for (char *p = t; *p; p++) *p = (char)tolower((unsigned char)*p);
    a->nshown_files = 0;
    for (int i = 0; i < a->dlg_all.n; i++) {
        a->dlg_scores[i] = score(a->dlg_all.v[i], t);
        if (a->dlg_scores[i]) a->shown_files[a->nshown_files++] = i;
    }
    sort_app = a;
    qsort(a->shown_files, (size_t)a->nshown_files, sizeof *a->shown_files, by_score);
    a->dlg_sel = 0;
    free(t);
}

/* ---- the box ------------------------------------------------------------------------------- */

static int shown_rows(app *a) { return a->dlg_kind != DLG_OPEN ? 0 : a->nshown_files < MAX_SHOW ? a->nshown_files : MAX_SHOW; }

static void place(app *a) {
    int rows = shown_rows(a);
    hxu_unit h = TITLE_H + FIELD_H + HXU_DP(12) + (a->dlg_kind == DLG_OPEN ? (rows ? rows : 1) * a->row_h + HXU_DP(6) : 0);
    hxu_unit top = MENUBAR_H + TOOLBAR_H + HXU_DP(10);
    hxu_set_anchor(a->dlg_box, (hxu_anchor){ 32768, 0, 32768, 0 }, -DLG_W / 2, top, DLG_W / 2, top + h);
    hxu_set_anchor(a->dlg_input, (hxu_anchor){ 0, 0, 65536, 0 }, HXU_DP(10), TITLE_H, -HXU_DP(10), TITLE_H + FIELD_H);
    hxu_invalidate(a->dlg_box);
}

static void dlg_close(app *a) {
    if (a->dlg_kind == DLG_NONE) return;
    a->dlg_kind = DLG_NONE;
    hxu_set_flags(a->dlg_scrim, HXU_HIDDEN, 0);
    sv_free(&a->dlg_all);
    free(a->dlg_scores); a->dlg_scores = NULL;
    free(a->shown_files); a->shown_files = NULL;
    a->nshown_files = 0;
    hxu_focus(a->dlg_prev_focus ? a->dlg_prev_focus : a->code_body);
}

static void dlg_show(app *a, int kind, const char *title, const char *initial, const char *hint) {
    menu_close(a);
    if (a->dlg_kind == DLG_NONE) a->dlg_prev_focus = hxu_focused(a->ui);
    a->dlg_kind = kind;
    snprintf(a->dlg_title, sizeof a->dlg_title, "%s", title);
    ed_free(&a->dlg_field.ed);
    ed_init(&a->dlg_field.ed);
    if (initial && *initial) ed_insert(&a->dlg_field.ed, initial, strlen(initial));
    a->dlg_field.x = 0;
    a->dlg_field.hint = hint;
    place(a);
    hxu_set_flags(a->dlg_scrim, 0, HXU_HIDDEN);
    hxu_raise(a->dlg_scrim);
    hxu_focus(a->dlg_input);
    caret_kick(a);
}

static void open_chosen(app *a, int i) {
    if (i < 0 || i >= a->nshown_files) return;
    char *rel = xstrdup(a->dlg_all.v[a->shown_files[i]]);
    dlg_close(a);
    app_open(a, rel, 0);
    free(rel);
}

static void box_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, HXU_DP(8), 0xFF2F3135u);
    hxu_stroke(c, b, HXU_DP(8), HXU_DP(1), 0xFF4A4D52u);
    hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(12), HXU_DP(17), a->dlg_title, -1, C_DIM);
    if (a->dlg_kind != DLG_OPEN) return;
    hxu_unit y0 = TITLE_H + FIELD_H + HXU_DP(8);
    int rows = shown_rows(a);
    if (!rows) hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), y0 + a->ascent + HXU_DP(2), "no file matches", -1, C_FAINT);
    for (int r = 0; r < rows; r++) {
        int i = a->dlg_top + r;
        if (i >= a->nshown_files) break;
        const char *path = a->dlg_all.v[a->shown_files[i]];
        hxu_unit y = y0 + r * a->row_h, base = y + a->ascent + (a->row_h - a->ascent) / 4;
        if (i == a->dlg_sel) hxu_fill(c, (hxu_rect){ HXU_DP(6), y, b.w - HXU_DP(12), a->row_h }, HXU_DP(4), C_SEL);
        const char *slash = strrchr(path, '/');
        const char *name = slash ? slash + 1 : path;
        hxu_unit w = hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), base, name, -1, C_TEXT);
        if (slash) hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(14) + w + HXU_DP(10), base, path, (int)(slash - path), C_FAINT);
    }
}

static void keep_sel_visible(app *a) {
    if (a->dlg_sel < a->dlg_top) a->dlg_top = a->dlg_sel;
    if (a->dlg_sel >= a->dlg_top + MAX_SHOW) a->dlg_top = a->dlg_sel - MAX_SHOW + 1;
    if (a->dlg_top < 0) a->dlg_top = 0;
}

static int box_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    if (e->type == HXU_EV_POINTER_DOWN && a->dlg_kind == DLG_OPEN) {
        hxu_unit y0 = TITLE_H + FIELD_H + HXU_DP(8);
        if (p->y >= y0) open_chosen(a, a->dlg_top + (p->y - y0) / a->row_h);
        return 1;
    }
    if (e->type == HXU_EV_WHEEL && a->dlg_kind == DLG_OPEN) {
        a->dlg_top += p->wheel_y > 0 ? 3 : -3;
        if (a->dlg_top > a->nshown_files - MAX_SHOW) a->dlg_top = a->nshown_files - MAX_SHOW;
        if (a->dlg_top < 0) a->dlg_top = 0;
        hxu_invalidate(s);
        return 1;
    }
    return e->type == HXU_EV_POINTER_DOWN || e->type == HXU_EV_POINTER_UP;
}

static int scrim_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_POINTER_DOWN) { dlg_close(a); return 1; }
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_WHEEL;
}

static void scrim_draw(hxu_surface *s, hxu_canvas *c) { hxu_fill(c, hxu_bounds(s), 0, 0x50000000u); }

static void input_changed(app *a, field *f) {
    (void)f;
    if (a->dlg_kind != DLG_OPEN) return;
    refilter(a);
    a->dlg_top = 0;
    place(a);
}

static int input_key(app *a, field *f, const hxu_key *k) {
    if (k->key == HXU_KEY_ESCAPE) { dlg_close(a); return 1; }
    if (a->dlg_kind == DLG_OPEN) {
        if (k->key == HXU_KEY_DOWN || k->key == HXU_KEY_UP) {
            int n = a->nshown_files;
            if (n) a->dlg_sel = (a->dlg_sel + (k->key == HXU_KEY_DOWN ? 1 : n - 1)) % n;
            keep_sel_visible(a);
            hxu_invalidate(a->dlg_box);
            return 1;
        }
        if (k->key == HXU_KEY_ENTER) { open_chosen(a, a->dlg_sel); return 1; }
        return 0;
    }
    if (k->key == HXU_KEY_ENTER) {
        char *t = ed_text(&f->ed, NULL);
        void (*done)(app *, const char *) = a->dlg_done;
        dlg_close(a);
        if (done) done(a, t);
        free(t);
        return 1;
    }
    return 0;
}

/* ---- what they're for ----------------------------------------------------------------------- */

void dialog_prompt(app *a, const char *title, const char *initial, const char *hint, void (*done)(app *, const char *)) {
    a->dlg_done = done;
    dlg_show(a, DLG_PROMPT, title, initial, hint);
}

static void rescan(app *a) {
    fnode *t = ftree_scan(&a->proj, a->tree);
    ftree_free(a->tree);
    a->tree = t;
    tree_refresh(a);
}

static void new_file_named(app *a, const char *name) {
    while (*name == ' ') name++;
    if (!*name) return;
    if (name[0] == '/' || strstr(name, "..")) { app_status(a, DIAG_ERROR, "new file: give a path inside the project, like src/x.c"); return; }
    size_t n = strlen(name);
    char *path = xprintf("%s/%s", a->proj.root, name);
    if (name[n - 1] == '/') {                        /* a folder */
        if (mkdirs(path)) app_status(a, DIAG_ERROR, "can't make %s", name);
        else { app_status(a, DIAG_OK, "made %s", name); rescan(a); }
        free(path);
        return;
    }
    if (mtime_ns(path) < 0) {
        if (write_file(path, "", 0)) { app_status(a, DIAG_ERROR, "can't make %s", name); free(path); return; }
        app_status(a, DIAG_OK, "made %s", name);
    } else app_status(a, DIAG_NOTE, "%s is already there: opened it", name);
    free(path);
    rescan(a);
    app_open(a, name, 0);
}

void dialog_new_file(app *a) {
    char *dir = NULL;
    if (a->cur && a->cur->rel[0] != '/') {           /* next to the file being edited */
        const char *slash = strrchr(a->cur->rel, '/');
        if (slash) dir = xprintf("%.*s/", (int)(slash - a->cur->rel + 1) - 1, a->cur->rel);
    }
    dialog_prompt(a, "New file: a path in the project, any extension (end it with / for a folder)", dir ? dir : "",
                  "src/name.c", new_file_named);
    free(dir);
}

void dialog_quick_open(app *a) {
    dlg_show(a, DLG_OPEN, "Open a file: type part of its name or path", NULL, "file name");
    walk(a->proj.root, "", &a->dlg_all);
    a->dlg_scores = xmalloc(sizeof *a->dlg_scores * (size_t)(a->dlg_all.n + 1));
    a->shown_files = xmalloc(sizeof *a->shown_files * (size_t)(a->dlg_all.n + 1));
    refilter(a);
    a->dlg_top = 0;
    place(a);
}

int dialog_open(app *a) { return a->dlg_kind != DLG_NONE; }

void dialog_build(app *a) {
    a->dlg_scrim = hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = "dialog", .anchor = HXU_STRETCH,
        .flags = HXU_HIDDEN, .draw = scrim_draw, .on = scrim_on, .user = a });
    a->dlg_box = hxu_surface_new(a->dlg_scrim, &(hxu_surface_desc){ .name = "box", .anchor = HXU_PIN(0, 0),
        .draw = box_draw, .on = box_on, .user = a });
    a->dlg_input = field_new(a, &a->dlg_field, a->dlg_box, "input", 0, NULL, input_changed, input_key);
    place(a);
}

void dialog_free(app *a) {
    sv_free(&a->dlg_all);
    free(a->dlg_scores);
    free(a->shown_files);
    ed_free(&a->dlg_field.ed);
}
