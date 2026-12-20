/* nav.c -- getting around the code, and changing it across files: Go to Definition and
 * Declaration (the language server's answer, else hxide's own index, symidx), Find References,
 * Rename Symbol, Replace in Project and its undo, and what "the project" means for each (the
 * find bar's scope: the whole project, the target's files, or the open files).
 *
 * Changes across files go into open files as one undo step each (unsaved, for you to look
 * over), and straight into the files that aren't open; Undo Replace in Project puts those back.
 * Only files under the project's folder are changed: `source =` files from outside it, and the
 * headers of an `incdir =` outside it, belong to other projects. */
#define _XOPEN_SOURCE 700
#include "symidx.h"
#include "ui.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int idc(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

/* ---- the index ------------------------------------------------------------------------------ */

/* up to date: files read again if they changed on disk, and open files as they are now */
static void refresh(app *a) {
    symidx *x = &a->w->idx;
    sx_refresh_project(x, &a->w->proj, a->w->tree);
    for (int i = 0; i < a->w->ndocs; i++) {
        doc *d = a->w->docs[i];
        if (!d->ok || !ed_modified(&d->ed) || !sx_c_file(d->rel)) continue;
        int f = sx_file(x, d->rel);
        if (f >= 0 && x->files[f].mtime == -1 && x->files[f].ver == d->ed.version) continue;
        size_t n;
        char *t = ed_text(&d->ed, &n);
        f = sx_set_text(x, d->rel, t, n);
        x->files[f].ver = d->ed.version;
        free(t);
    }
}

/* the identifier at the caret (or just before it), or the selection if it's one */
static char *word_at_caret(app *a, epos *start) {
    doc *d = a->w->cur;
    if (!d || !d->ok) return NULL;
    editor *e = &d->ed;
    const eline *l = &e->l[e->cur.line];
    int s = e->cur.col, t = e->cur.col;
    while (s > 0 && idc((unsigned char)l->s[s - 1])) s--;
    while (t < l->n && idc((unsigned char)l->s[t])) t++;
    if (s == t || isdigit((unsigned char)l->s[s])) return NULL;
    if (start) *start = (epos){ e->cur.line, s };
    char *w = xmalloc((size_t)(t - s) + 1);
    memcpy(w, l->s + s, (size_t)(t - s));
    w[t - s] = 0;
    return w;
}

static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

static int stem_eq(const char *a, const char *b) {   /* foo.c and foo.h */
    const char *da = strrchr(a, '.'), *db = strrchr(b, '.');
    size_t na = da ? (size_t)(da - a) : strlen(a), nb = db ? (size_t)(db - b) : strlen(b);
    return na == nb && !strncmp(a, b, na);
}

/* how likely the one meant: this file's own, what it includes and its pair, what the target builds */
static int rank(app *a, const sym *s) {
    const symidx *x = &a->w->idx;
    const char *path = x->files[s->file].path, *cur = a->w->cur ? a->w->cur->rel : "";
    int r = 0;
    if (!strcmp(path, cur)) r += 8;
    int cf = sx_file(x, cur);
    if (cf >= 0)
        for (int i = 0; i < x->files[cf].includes.n; i++) {
            const char *inc = x->files[cf].includes.v[i];
            size_t n = strlen(inc);
            if (n > 2 && !strncmp(base_name(path), inc + 1, n - 2) && strlen(base_name(path)) == n - 2) r += 2;
        }
    if (stem_eq(base_name(path), base_name(cur))) r += 1;
    fnode *f = ftree_find(a->w->tree, path);
    if (f && f->kind == FILE_EXCLUDED) r -= 4;        /* not built in this target */
    if (starts_with(path, "../") || path[0] == '/') r -= 1;
    return r;
}

/* ---- going there ------------------------------------------------------------------------------ */

void nav_jump(app *a, const char *path, int line, int col) {
    if (a->w->cur) {                                   /* to come back to: Alt+Left */
        if (a->w->nback == 32) { free(a->w->back[0].rel); memmove(a->w->back, a->w->back + 1, sizeof a->w->back[0] * 31); a->w->nback--; }
        a->w->back[a->w->nback].rel = xstrdup(a->w->cur->rel);
        a->w->back[a->w->nback].at = a->w->cur->ed.cur;
        a->w->nback++;
    }
    app_open(a, path, line + 1);
    if (a->w->cur && a->w->cur->ok) { ed_set_cursor(&a->w->cur->ed, (epos){ line, col }, 0); code_changed(a); }
}

static struct { char path[1024]; int line, col; } picks[24];   /* the menu of places to go */

static void go_pick(app *a, void *arg) {
    int i = (int)(intptr_t)arg;
    nav_jump(a, picks[i].path, picks[i].line, picks[i].col);
}

static int *cmp_ranks;                                /* for qsort: the candidates' ranks */
static int by_rank(const void *p, const void *q) {
    int i = *(const int *)p, j = *(const int *)q;
    return cmp_ranks[j] - cmp_ranks[i] ? cmp_ranks[j] - cmp_ranks[i] : i - j;
}

void nav_index_goto(app *a, int decl) {
    epos at;
    char *name = word_at_caret(a, &at);
    if (!name) { app_status(a, DIAG_WARNING, "put the caret on a name first"); return; }
    refresh(a);
    symidx *x = &a->w->idx;
    int all[256], n = sx_lookup(x, name, all, 256);
    if (n > 256) n = 256;
    int want[256], nw = 0, other[256], no = 0;
    for (int i = 0; i < n; i++) {
        const sym *s = &x->syms[all[i]];
        if (!strcmp(x->files[s->file].path, a->w->cur->rel) && s->line == at.line && s->col == at.col) continue;   /* where we are */
        if (s->def == !decl) want[nw++] = all[i]; else other[no++] = all[i];
    }
    int *c = nw ? want : other, nc = nw ? nw : no;
    if (!nc) {
        app_status(a, DIAG_WARNING, n ? "%s: this is the only place it's %s" : "no %s for %s (hxide's index: C, file scope)",
                   n ? name : decl ? "declaration" : "definition", n ? (decl ? "declared" : "defined") : name);
        free(name);
        return;
    }
    int ranks[256], order[256];
    for (int i = 0; i < nc; i++) { ranks[i] = rank(a, &x->syms[c[i]]); order[i] = i; }
    cmp_ranks = ranks;
    qsort(order, (size_t)nc, sizeof *order, by_rank);
    if (nc == 1 || ranks[order[0]] > ranks[order[1]]) {   /* one is the likeliest */
        const sym *s = &x->syms[c[order[0]]];
        nav_jump(a, x->files[s->file].path, s->line, s->col);
        if (nc > 1) app_status(a, DIAG_NONE, "%s: %d places; this one is the likeliest (built here, or this file's)", name, nc);
        free(name);
        return;
    }
    mitem m[24];                                      /* else: a menu of them */
    int k = nc < 24 ? nc : 24;
    char labels[24][1100];
    for (int i = 0; i < k; i++) {
        const sym *s = &x->syms[c[order[i]]];
        snprintf(picks[i].path, sizeof picks[i].path, "%s", x->files[s->file].path);
        picks[i].line = s->line;
        picks[i].col = s->col;
        snprintf(labels[i], sizeof labels[i], "%.900s:%d   %s%s", picks[i].path, s->line + 1, sx_kind_name(s->kind), s->def ? "" : " (declared)");
        m[i] = (mitem){ labels[i], NULL, -1, 1, 0, go_pick, (void *)(intptr_t)i };
    }
    hxu_unit cx, cy;
    code_caret_xy(a, &cx, &cy);
    hxu_unit ox, oy;                                  /* the code pane's place in the window */
    hxu_to_local(a->code_pane, 0, 0, &ox, &oy);
    menu_popup(a, cx - ox, cy - oy, m, k);
    app_status(a, DIAG_NONE, "%s is %s in %d places: pick one", name, decl ? "declared" : "defined", nc);
    free(name);
}

/* #include "x.h" under the caret: that file, if it can be found */
static int goto_include(app *a) {
    doc *d = a->w->cur;
    const eline *l = &d->ed.l[d->ed.cur.line];
    char *inc = sx_include_on(l->s, (size_t)l->n);
    if (!inc) return 0;
    size_t n = strlen(inc);
    inc[n - 1] = 0;
    const char *want = inc + 1;
    char *found = NULL, *dir = xstrdup(d->rel);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0; else strcpy(dir, ".");
    if (inc[0] == '"') {                              /* beside it first */
        char *p = !strcmp(dir, ".") ? xstrdup(want) : xprintf("%s/%s", dir, want);
        char *abs = p[0] == '/' ? xstrdup(p) : xprintf("%s/%s", a->w->proj.root, p);
        if (mtime_ns(abs) >= 0) found = p; else free(p);
        free(abs);
    }
    for (int i = 0; !found && i < a->w->proj.incdirs.n; i++) {
        const char *id = a->w->proj.incdirs.v[i];
        char *p = !strcmp(id, ".") ? xstrdup(want) : xprintf("%s/%s", id, want);
        char *abs = p[0] == '/' ? xstrdup(p) : xprintf("%s/%s", a->w->proj.root, p);
        if (mtime_ns(abs) >= 0) found = p; else free(p);
        free(abs);
    }
    if (!found) {                                     /* anywhere in the index, by its name */
        refresh(a);
        for (int i = 0; i < a->w->idx.nfiles && !found; i++) {
            const char *p = a->w->idx.files[i].path;
            size_t pn = strlen(p), wn = strlen(want);
            if (pn >= wn && !strcmp(p + pn - wn, want) && (pn == wn || p[pn - wn - 1] == '/')) found = xstrdup(p);
        }
    }
    if (found) nav_jump(a, found, 0, 0);
    else if (inc[0] == '<') app_status(a, DIAG_WARNING, "%s is a system header (not in the project or its incdirs)", want);
    else app_status(a, DIAG_WARNING, "can't find %s (not beside this file or in an incdir)", want);
    free(found);
    free(dir);
    free(inc);
    return 1;
}

static void nav_goto(app *a, int decl) {
    doc *d = a->w->cur;
    if (!d || !d->ok) return;
    if (!a->w->proj.cargo && goto_include(a)) return;
    if (lang_goto(a, decl)) return;                   /* the language server answers; if it finds nothing, the index does */
    if (a->w->proj.cargo) { app_status(a, DIAG_WARNING, "going to definitions in Rust needs rust-analyzer"); return; }
    nav_index_goto(a, decl);
}

void nav_goto_def(app *a) { nav_goto(a, 0); }
void nav_goto_decl(app *a) { nav_goto(a, 1); }

/* ---- which files ------------------------------------------------------------------------------- */

static int under_root(const char *rel) { return rel[0] != '/' && !starts_with(rel, "../"); }

static void tree_walk(const fnode *n, int scope, strv *out) {
    for (int i = 0; i < n->nkids; i++) {
        const fnode *k = n->kids[i];
        if (k->is_dir) { tree_walk(k, scope, out); continue; }
        if (scope == SCOPE_TARGET && k->kind != FILE_SOURCE && k->kind != FILE_TEST && !is_header_file(k->rel)) continue;
        if (!sv_has(out, k->rel)) sv_push(out, k->rel);
    }
}

/* the files a search, or a change, goes through: the project's (with c_only, the C files of the
   index, its incdirs' headers too), the target's (its sources and tests, and the headers), or the open ones */
void scope_files(app *a, int scope, int c_only, strv *out) {
    if (scope == SCOPE_OPEN) {
        for (int i = 0; i < a->w->ndocs; i++) if (a->w->docs[i]->ok && (!c_only || sx_c_file(a->w->docs[i]->rel))) sv_push(out, a->w->docs[i]->rel);
        return;
    }
    strv all = { 0 };
    if (c_only && scope == SCOPE_PROJECT) sx_project_files(&a->w->proj, a->w->tree, &all);
    else tree_walk(a->w->tree, scope, &all);
    for (int i = 0; i < all.n; i++) if (!c_only || sx_c_file(all.v[i])) sv_push(out, all.v[i]);
    sv_free(&all);
}

const char *scope_name(app *a) {
    static char t[96];
    if (a->find_scope == SCOPE_OPEN) return "the open files";
    if (a->find_scope != SCOPE_TARGET) return "the project";
    snprintf(t, sizeof t, "target %s", a->w->proj.target ? a->w->proj.target : "");
    return t;
}

/* a file's text, as it is now: the open file's, else the disk's. NULL if it isn't text. */
static char *text_of(app *a, const char *rel, size_t *n) {
    doc *d = doc_find(a, rel);
    if (d) return d->ok ? ed_text(&d->ed, n) : NULL;
    char *path = rel[0] == '/' ? xstrdup(rel) : xprintf("%s/%s", a->w->proj.root, rel);
    char *t = read_file(path, n);
    free(path);
    if (t && (*n > 8 << 20 || memchr(t, 0, *n))) { free(t); return NULL; }
    return t;
}

/* ---- references ------------------------------------------------------------------------------- */

typedef struct { epos *v; int n, cap; } spans;
static void span_add(void *ctx, int line, int col) {
    spans *s = ctx;
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 32; s->v = realloc(s->v, sizeof *s->v * (size_t)s->cap); }
    s->v[s->n++] = (epos){ line, col };
}

static const char *line_of(const char *t, size_t n, int line, int *len) {
    const char *p = t, *end = t + n;
    for (int i = 0; i < line && p < end; i++) { const char *nl = memchr(p, '\n', (size_t)(end - p)); p = nl ? nl + 1 : end; }
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    *len = (int)((nl ? nl : end) - p);
    if (*len && p[*len - 1] == '\r') (*len)--;
    return p;
}

void nav_refs(app *a) {
    char *name = word_at_caret(a, NULL);
    if (!name) { app_status(a, DIAG_WARNING, "put the caret on a name first"); return; }
    strv files = { 0 };
    scope_files(a, a->find_scope, 1, &files);
    out_clear(a);
    char *head = xprintf("$ references %s (C files in %s; code only, not comments or strings)", name, scope_name(a));
    out_add(a, head);
    free(head);
    int hits = 0, nfiles = 0;
    for (int i = 0; i < files.n && hits < 5000; i++) {
        size_t n;
        char *t = text_of(a, files.v[i], &n);
        if (!t) continue;
        spans s = { 0 };
        sx_refs(t, n, name, span_add, &s);
        for (int k = 0; k < s.n && hits < 5000; k++, hits++) {
            int len;
            const char *l = line_of(t, n, s.v[k].line, &len);
            while (len && (*l == ' ' || *l == '\t')) { l++; len--; }
            char *row = xprintf("%s:%d:%d: %.*s", files.v[i], s.v[k].line + 1, s.v[k].col + 1, len > 200 ? 200 : len, l);
            out_add_at(a, row, DIAG_MATCH, files.v[i], s.v[k].line + 1, s.v[k].col + 1);
            free(row);
        }
        nfiles += s.n > 0;
        free(s.v);
        free(t);
    }
    app_status(a, hits ? DIAG_OK : DIAG_WARNING, "%d reference%s to %s in %d file%s", hits, hits == 1 ? "" : "s", name, nfiles, nfiles == 1 ? "" : "s");
    a->w->out_scroll = 0;
    a->w->out_follow = 0;
    hxu_invalidate(a->out_body);
    sv_free(&files);
    free(name);
}

/* ---- changing files --------------------------------------------------------------------------- */

static void undo_forget(ws *w) {
    for (int i = 0; i < w->nrundo; i++) { free(w->rundo[i].rel); free(w->rundo[i].old); free(w->rundo[i].now); }
    free(w->rundo);
    w->rundo = NULL;
    w->nrundo = 0;
}

/* spans (each len bytes) in one file become `with`: the open file's editor, else the file on disk */
static int change_file(app *a, const char *rel, const epos *at, const int *len, int n, const char *with) {
    doc *d = doc_find(a, rel);
    ws *w = a->w;
    w->rundo = realloc(w->rundo, sizeof *w->rundo * (size_t)(w->nrundo + 1));
    struct repl_undo *u = &w->rundo[w->nrundo];
    memset(u, 0, sizeof *u);
    int done;
    if (d) {
        if (!d->ok) return 0;
        done = ed_replace_spans(&d->ed, at, len, n, with);
        if (!done) return 0;
        u->open = 1;
        u->ver = d->ed.version;
        lang_edited(a, d);
    } else {
        char *path = xprintf("%s/%s", w->proj.root, rel);
        editor e;
        ed_init(&e);
        size_t on;
        char *old = read_file(path, &on);
        done = old && !ed_load(&e, path) && !e.binary ? ed_replace_spans(&e, at, len, n, with) : 0;
        if (done && ed_save(&e, path)) { app_status(a, DIAG_ERROR, "can't write %s", rel); done = 0; }
        if (done) { u->old = old; u->old_n = on; u->now = read_file(path, &u->now_n); old = NULL; }
        free(old);
        ed_free(&e);
        free(path);
        if (!done) return 0;
    }
    u->rel = xstrdup(rel);
    w->nrundo++;
    return done;
}

typedef struct { int files, open, written, outside, changes; } tally;

static void say_tally(app *a, const tally *t, const char *what) {
    char how[160] = "", more[200] = "";
    if (t->open && t->written) snprintf(how, sizeof how, " (%d open, not saved yet; %d written)", t->open, t->written);
    else if (t->open) snprintf(how, sizeof how, " (open, not saved yet)");
    if (t->outside) snprintf(more, sizeof more, "; %d in files outside the project's folder left alone", t->outside);
    app_status(a, t->changes ? DIAG_OK : DIAG_WARNING, "%s %d in %d file%s%s%s", what, t->changes,
               t->files, t->files == 1 ? "" : "s", how, more);
}

static void say_file(app *a, const char *rel, int n, int open) {
    char *row = xprintf("%s: %d changed%s", rel, n, open ? " (open: not saved yet)" : "");
    out_add_at(a, row, DIAG_MATCH, rel, 0, 0);
    free(row);
}

/* ---- rename -------------------------------------------------------------------------------------- */

static char *renaming;

static void rename_to(app *a, const char *to) {
    char *from = renaming;
    renaming = NULL;
    if (!from) return;
    if (!*to || !idc((unsigned char)*to) || isdigit((unsigned char)*to)) { app_status(a, DIAG_WARNING, "\"%s\" isn't a name", to); free(from); return; }
    for (const char *p = to; *p; p++) if (!idc((unsigned char)*p)) { app_status(a, DIAG_WARNING, "\"%s\" isn't a name", to); free(from); return; }
    if (!strcmp(from, to)) { free(from); return; }
    strv files = { 0 };
    scope_files(a, SCOPE_PROJECT, 1, &files);
    undo_forget(a->w);
    out_clear(a);
    char *head = xprintf("$ rename %s -> %s (the project's C files; code only, not comments or strings)", from, to);
    out_add(a, head);
    free(head);
    tally t = { 0 };
    for (int i = 0; i < files.n; i++) {
        size_t n;
        char *text = text_of(a, files.v[i], &n);
        if (!text) continue;
        spans s = { 0 };
        sx_refs(text, n, from, span_add, &s);
        free(text);
        if (!s.n) continue;
        if (!under_root(files.v[i])) { t.outside += s.n; free(s.v); continue; }
        int *len = xmalloc(sizeof *len * (size_t)s.n);
        for (int k = 0; k < s.n; k++) len[k] = (int)strlen(from);
        int open = doc_find(a, files.v[i]) != NULL;
        int done = change_file(a, files.v[i], s.v, len, s.n, to);
        if (done) { t.files++; t.changes += done; if (open) t.open++; else t.written++; say_file(a, files.v[i], done, open); }
        free(len);
        free(s.v);
    }
    char what[160];
    snprintf(what, sizeof what, "renamed %s to %s:", from, to);
    say_tally(a, &t, what);
    code_changed(a);
    hxu_invalidate(a->out_body);
    sv_free(&files);
    free(from);
}

void nav_rename(app *a) {
    char *name = word_at_caret(a, NULL);
    if (!name) { app_status(a, DIAG_WARNING, "put the caret on a name first"); return; }
    if (a->w->running) { app_status(a, DIAG_WARNING, "%s is still running", a->w->running); free(name); return; }
    free(renaming);
    renaming = name;
    char *title = xprintf("Rename %s to", name);
    dialog_prompt(a, title, name, "every use in the project's C files (not comments or strings): open files stay unsaved", rename_to);
    free(title);
}

/* ---- replace in project --------------------------------------------------------------------------- */

void replace_in_project(app *a, const char *needle, const char *with, int flags) {
    if (!*needle) return;
    if (a->w->running) { app_status(a, DIAG_WARNING, "%s is still running", a->w->running); return; }
    strv files = { 0 };
    scope_files(a, a->find_scope, 0, &files);
    undo_forget(a->w);
    out_clear(a);
    char *head = xprintf("$ replace %s\"%s\" with \"%s\" in %s", flags & FIND_CASE ? "(case) " : "", needle, with, scope_name(a));
    out_add(a, head);
    free(head);
    tally t = { 0 };
    int nn = (int)strlen(needle);
    for (int i = 0; i < files.n; i++) {
        doc *d = doc_find(a, files.v[i]);
        editor tmp, *e = d ? &d->ed : &tmp;
        if (d && !d->ok) continue;
        if (!d) {
            char *path = files.v[i][0] == '/' ? xstrdup(files.v[i]) : xprintf("%s/%s", a->w->proj.root, files.v[i]);
            ed_init(&tmp);
            int bad = ed_load(&tmp, path) || tmp.binary || tmp.n >= 200000;
            free(path);
            if (bad) { ed_free(&tmp); continue; }
        }
        spans s = { 0 };
        for (int ln = 0; ln < e->n; ln++)
            for (int m = ed_find_at(e, ln, 0, needle, flags); m >= 0; m = ed_find_at(e, ln, m + nn, needle, flags)) span_add(&s, ln, m);
        if (!d) ed_free(&tmp);
        if (!s.n) continue;
        if (!under_root(files.v[i])) { t.outside += s.n; free(s.v); continue; }
        int *len = xmalloc(sizeof *len * (size_t)s.n);
        for (int k = 0; k < s.n; k++) len[k] = nn;
        int done = change_file(a, files.v[i], s.v, len, s.n, with);
        if (done) { t.files++; t.changes += done; if (d) t.open++; else t.written++; say_file(a, files.v[i], done, d != NULL); }
        free(len);
        free(s.v);
    }
    say_tally(a, &t, "replaced");
    code_changed(a);
    hxu_invalidate(a->out_body);
    sv_free(&files);
}

int replace_undo_live(app *a) { return a->w->nrundo > 0; }

void replace_undo(app *a) {
    ws *w = a->w;
    int back = 0, skipped = 0;
    for (int i = w->nrundo - 1; i >= 0; i--) {
        struct repl_undo *u = &w->rundo[i];
        doc *d = doc_find(a, u->rel);
        if (u->open) {                                 /* the open file: its undo step, if nothing came after */
            if (d && d->ok && d->ed.version == u->ver && ed_undo(&d->ed)) { back++; lang_edited(a, d); }
            else skipped++;
            continue;
        }
        if (d && ed_modified(&d->ed)) { skipped++; continue; }   /* opened and changed since */
        char *path = xprintf("%s/%s", w->proj.root, u->rel);
        size_t n;
        char *now = read_file(path, &n);
        if (now && n == u->now_n && !memcmp(now, u->now, n) && !write_file(path, u->old, u->old_n)) {
            back++;
            if (d) doc_open(a, u->rel);                /* opened since: it reads the old text again */
        } else skipped++;
        free(now);
        free(path);
    }
    undo_forget(w);
    app_status(a, skipped ? DIAG_WARNING : DIAG_OK, "put %d file%s back%s", back, back == 1 ? "" : "s",
               skipped ? " (some had changed since, and were left as they are)" : "");
    code_changed(a);
}

void nav_free(app *a) {
    undo_forget(a->w);
    sx_free(&a->w->idx);
}
