/* model.c -- see model.h. */
#define _XOPEN_SOURCE 700
#include "model.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- the file tree ------------------------------------------------------------------ */

static int hidden_or_out(const char *rel, const char *name) {
    if (name[0] == '.') return 1;
    return !strchr(rel, '/') && (!strcmp(name, "build") || !strcmp(name, "dist"));
}

static int node_cmp(const void *a, const void *b) {
    const fnode *x = *(fnode *const *)a, *y = *(fnode *const *)b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return strcmp(x->name, y->name);
}

static fnode *node_new(const char *name, const char *rel, int is_dir, int depth) {
    fnode *n = xmalloc(sizeof *n);
    memset(n, 0, sizeof *n);
    n->name = xstrdup(name);
    n->rel = xstrdup(rel);
    n->is_dir = is_dir;
    n->depth = depth;
    n->kind = FILE_OTHER;
    return n;
}

static void scan_dir(const project *p, fnode *dir, const fnode *old) {
    char *path = dir->rel[0] == '/' ? xstrdup(dir->rel) : *dir->rel ? xprintf("%s/%s", p->root, dir->rel) : xstrdup(p->root);
    DIR *d = opendir(path);
    if (!d) { free(path); return; }
    struct dirent *e;
    int cap = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *rel = *dir->rel ? xprintf("%s/%s", dir->rel, e->d_name) : xstrdup(e->d_name);
        if (hidden_or_out(rel, e->d_name)) { free(rel); continue; }
        char *full = xprintf("%s/%s", path, e->d_name);
        struct stat st;
        int ok = !lstat(full, &st) && (S_ISDIR(st.st_mode) || S_ISREG(st.st_mode) || S_ISLNK(st.st_mode));
        free(full);
        if (ok) {
            if (dir->nkids == cap) { cap = cap ? cap * 2 : 16; dir->kids = xrealloc(dir->kids, sizeof *dir->kids * (size_t)cap); }
            dir->kids[dir->nkids++] = node_new(e->d_name, rel, S_ISDIR(st.st_mode), dir->depth + 1);
        }
        free(rel);
    }
    closedir(d);
    free(path);
    if (dir->nkids > 1) qsort(dir->kids, (size_t)dir->nkids, sizeof *dir->kids, node_cmp);
    for (int i = 0; i < dir->nkids; i++) {
        fnode *k = dir->kids[i];
        if (!k->is_dir) { k->kind = proj_classify(p, k->rel); k->listed = proj_in_folders(p, k->rel); continue; }
        const fnode *was = old ? ftree_find((fnode *)old, k->rel) : NULL;
        k->expanded = was && was->expanded;
        scan_dir(p, k, old);
    }
}

fnode *ftree_scan(const project *p, const fnode *old) {
    fnode *root = node_new("", "", 1, -1);
    root->expanded = 1;
    scan_dir(p, root, old);
    for (int i = 0; i < p->folders.n; i++) {          /* folder = ../common: its own top-level folder */
        const char *f = p->folders.v[i];
        if (f[0] != '/' && !starts_with(f, "../") && strcmp(f, "..")) continue;
        fnode *g = node_new(f, f, 1, 0);
        g->ext_folder = 1;
        const fnode *was = old ? ftree_find((fnode *)old, f) : NULL;
        g->expanded = was ? was->expanded : 1;
        scan_dir(p, g, old);
        root->kids = xrealloc(root->kids, sizeof *root->kids * (size_t)(root->nkids + 1));
        root->kids[root->nkids++] = g;
    }
    if (p->extern_src.n) {                           /* source = files from outside the folder */
        fnode *g = node_new("outside the folder", "\x01outside", 1, 0);
        g->outside = 1;
        const fnode *was = old ? ftree_find((fnode *)old, g->rel) : NULL;
        g->expanded = was ? was->expanded : 1;
        g->kids = xmalloc(sizeof *g->kids * (size_t)p->extern_src.n);
        for (int i = 0; i < p->extern_src.n; i++) {
            const char *r = p->extern_src.v[i], *base = strrchr(r, '/');
            fnode *k = node_new(base ? base + 1 : r, r, 0, 1);
            k->outside = 1;
            k->kind = FILE_SOURCE;
            g->kids[g->nkids++] = k;
        }
        root->kids = xrealloc(root->kids, sizeof *root->kids * (size_t)(root->nkids + 1));
        root->kids[root->nkids++] = g;
    }
    return root;
}

int is_header_file(const char *rel) {
    static const char *const ext[] = { ".h", ".hh", ".hpp", ".hxx", ".h++", ".inc", ".inl", NULL };
    for (int i = 0; ext[i]; i++) if (ends_with(rel, ext[i])) return 1;
    return 0;
}

static int in_project(const fnode *n) {
    if (n->outside) return 1;
    if (!n->is_dir) return n->kind != FILE_OTHER || (is_header_file(n->rel) && n->listed) ||
                           (!strchr(n->rel, '/') && (ends_with(n->rel, ".hxproj") || !strcmp(n->name, "Cargo.toml")));
    for (int i = 0; i < n->nkids; i++) if (in_project(n->kids[i])) return 1;
    return 0;
}

static void project_rows_of(fnode *n, fnode ***rows, int *count, int *cap) {
    for (int i = 0; i < n->nkids; i++) {
        if (!in_project(n->kids[i])) continue;
        if (*count == *cap) { *cap = *cap ? *cap * 2 : 64; *rows = xrealloc(*rows, sizeof **rows * (size_t)*cap); }
        (*rows)[(*count)++] = n->kids[i];
        if (n->kids[i]->is_dir && n->kids[i]->expanded) project_rows_of(n->kids[i], rows, count, cap);
    }
}

int ftree_project_rows(fnode *root, fnode ***rows) {
    int count = 0, cap = 0;
    *rows = NULL;
    project_rows_of(root, rows, &count, &cap);
    return count;
}

void ftree_free(fnode *n) {
    if (!n) return;
    for (int i = 0; i < n->nkids; i++) ftree_free(n->kids[i]);
    free(n->kids); free(n->name); free(n->rel); free(n);
}

void ftree_classify(fnode *n, const project *p) {
    if (!n->is_dir && !n->outside) { n->kind = proj_classify(p, n->rel); n->listed = proj_in_folders(p, n->rel); }
    for (int i = 0; i < n->nkids; i++) ftree_classify(n->kids[i], p);
}

fnode *ftree_find(fnode *n, const char *rel) {
    if (!strcmp(n->rel, rel)) return n;
    for (int i = 0; i < n->nkids; i++) {
        fnode *k = n->kids[i];
        size_t l = strlen(k->rel);
        if (!strcmp(k->rel, rel) || (k->is_dir && !strncmp(k->rel, rel, l) && rel[l] == '/')) {
            fnode *f = ftree_find(k, rel);
            if (f) return f;
        }
    }
    return NULL;
}

void ftree_reveal(fnode *root, const char *rel) {
    char *r = xstrdup(rel);
    for (char *c = r; (c = strchr(c, '/')); c++) {
        *c = 0;
        fnode *d = ftree_find(root, r);
        if (d && d->is_dir) d->expanded = 1;
        *c = '/';
    }
    free(r);
}

static void rows_of(fnode *n, fnode ***rows, int *count, int *cap) {
    for (int i = 0; i < n->nkids; i++) {
        if (*count == *cap) { *cap = *cap ? *cap * 2 : 64; *rows = xrealloc(*rows, sizeof **rows * (size_t)*cap); }
        (*rows)[(*count)++] = n->kids[i];
        if (n->kids[i]->is_dir && n->kids[i]->expanded) rows_of(n->kids[i], rows, count, cap);
    }
}

int ftree_rows(fnode *root, fnode ***rows) {
    int count = 0, cap = 0;
    *rows = NULL;
    rows_of(root, rows, &count, &cap);
    return count;
}

/* ---- the project file's excludes ------------------------------------------------------- */

/* the value of a `key = value` line (comments and spaces dropped), or NULL */
static char *line_value(const char *line, const char *key) {
    char *l = xstrdup(line);
    for (char *c = l; *c; c++)
        if ((*c == '#' || *c == ';') && (c == l || c[-1] == ' ' || c[-1] == '\t')) { *c = 0; break; }
    char *s = l;
    while (*s == ' ' || *s == '\t') s++;
    size_t k = strlen(key);
    char *v = NULL;
    if (!strncmp(s, key, k)) {
        char *e = s + k;
        while (*e == ' ' || *e == '\t') e++;
        if (*e == '=') {
            e++;
            while (*e == ' ' || *e == '\t') e++;
            char *end = e + strlen(e);
            while (end > e && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = 0;
            v = xstrdup(e);
        }
    }
    free(l);
    return v;
}

static int write_lines(const char *file, const strv *lines) {
    buf b = { 0 };
    for (int i = 0; i < lines->n; i++) { buf_adds(&b, lines->v[i]); buf_add(&b, "\n", 1); }
    int rc = write_file(file, b.s ? b.s : "", b.n);
    buf_free(&b);
    return rc;
}

static int reload(project *p, char *err, size_t nerr) {
    char *file = xstrdup(p->file), *target = p->target ? xstrdup(p->target) : NULL;
    proj_free(p);
    int rc = proj_load_target(file, target, p, err, nerr);
    free(file); free(target);
    return rc;
}

/* the lines of the section a change goes in: the loaded target's, else the top one */
static void section_lines(const strv *lines, const char *target, int *from, int *to) {
    *from = 0;
    *to = lines->n;
    int in = !target;
    for (int i = 0; i < lines->n; i++) {
        const char *s = lines->v[i];
        while (*s == ' ' || *s == '\t') s++;
        if (*s != '[') continue;
        if (in) { *to = i; return; }
        const char *t = s + 1;
        while (*t == ' ') t++;
        if (strncmp(t, "target", 6)) continue;
        t += 6;
        while (*t == ' ' || *t == '\t') t++;
        size_t n = strlen(target);
        const char *e = t + n;
        while (*e == ' ' || *e == '\t') e++;
        if (!strncmp(t, target, n) && *e == ']') { in = 1; *from = i + 1; }
    }
}

int proj_set_excluded(project *p, const char *rel, int exclude, char *err, size_t nerr) {
    char *text = read_file(p->file, NULL);
    if (!text) { snprintf(err, nerr, "can't read %s", p->file); return -1; }
    strv lines = { 0 };
    for (char *l = text, *n; l; l = n) {
        n = strchr(l, '\n');
        if (n) *n++ = 0;
        if (n || *l) sv_push(&lines, l);
    }
    free(text);

    /* drop the lines that say the opposite about exactly this file (with targets: in the loaded one's section) */
    int from, to;
    section_lines(&lines, p->target, &from, &to);
    char *opposite = exclude ? xprintf("!%s", rel) : xstrdup(rel);
    for (int i = from; i < to; i++) {
        char *v = line_value(lines.v[i], "exclude");
        int drop = v && (!strcmp(v, opposite) || (v[0] != '!' && v[0] == '/' && !exclude && !strcmp(v + 1, rel)));
        free(v);
        if (drop) { free(lines.v[i]); memmove(&lines.v[i], &lines.v[i + 1], sizeof *lines.v * (size_t)(lines.n - i - 1)); lines.n--; i--; to--; }
    }
    free(opposite);
    char *file = xstrdup(p->file);
    int rc = write_lines(file, &lines);
    if (!rc) rc = reload(p, err, nerr);
    if (!rc && (proj_classify(p, rel) == FILE_EXCLUDED) != exclude) {   /* patterns still disagree: say it outright */
        section_lines(&lines, p->target, &from, &to);
        int at = to;                                  /* the end of the section */
        while (at > from && !*lines.v[at - 1]) at--;  /* before the blank lines above the next */
        char *add = xprintf(exclude ? "exclude = %s" : "exclude = !%s", rel);
        sv_push_own(&lines, add);                     /* grow, then move it into place */
        memmove(&lines.v[at + 1], &lines.v[at], sizeof *lines.v * (size_t)(lines.n - 1 - at));
        lines.v[at] = add;
        rc = write_lines(file, &lines);
        if (!rc) rc = reload(p, err, nerr);
    }
    if (!rc && (proj_classify(p, rel) == FILE_EXCLUDED) != exclude) {
        snprintf(err, nerr, "%s: the project file didn't take the change", rel);
        rc = -1;
    }
    free(file);
    sv_free(&lines);
    return rc;
}

/* ---- diagnostics ----------------------------------------------------------------------- */

static int is_src_ext(const char *s, size_t n) {
    static const char *const ext[] = { ".c", ".h", ".cc", ".cpp", ".cxx", ".c++", ".hh", ".hpp", ".hxx",
                                       ".inl", ".s", ".S", ".rs", ".m", NULL };
    for (int i = 0; ext[i]; i++) {
        size_t k = strlen(ext[i]);
        if (n > k && !strncmp(s + n - k, ext[i], k)) return 1;
    }
    return 0;
}

diag diag_parse(const char *line) {
    diag d;
    memset(&d, 0, sizeof d);
    /* a path ending in a source extension, then :line, at the start or after a space or "(" */
    for (const char *c = line; *c; c++) {
        if (c != line && c[-1] != ' ' && c[-1] != '(' && c[-1] != '\t') continue;
        const char *colon = c;
        while (*colon && *colon != ':' && *colon != ' ' && *colon != '(' && *colon != ')') colon++;
        if (*colon != ':' || !isdigit((unsigned char)colon[1]) || !is_src_ext(c, (size_t)(colon - c))) continue;
        size_t n = (size_t)(colon - c);
        if (n >= sizeof d.file) continue;
        memcpy(d.file, c, n);
        d.file[n] = 0;
        char *e;
        d.line = (int)strtol(colon + 1, &e, 10);
        if (*e == ':' && isdigit((unsigned char)e[1])) d.col = (int)strtol(e + 1, &e, 10);
        const char *rest = e;                          /* after file:line[:col] */
        if (starts_with(line, "FAIL") || starts_with(line, "CRASH") || starts_with(line, "TIMEOUT") || strstr(rest, " failed") ||
            strstr(rest, " killed ") || strstr(rest, " timed out")) d.kind = DIAG_FAIL;   /* crashes and hangs too */
        else if (strstr(rest, "error") || strstr(rest, "undefined reference") || strstr(rest, "multiple definition"))
            d.kind = DIAG_ERROR;                       /* the linker's too */
        else if (strstr(rest, "warning")) d.kind = DIAG_WARNING;
        else d.kind = DIAG_NOTE;                       /* notes, "In file included from ..." */
        return d;
    }
    if (starts_with(line, "BLOCKED ")) d.kind = DIAG_WARNING;   /* hxci: a dependency failed, so it didn't run */
    else if (starts_with(line, "PASS ") || strstr(line, " up to date") ||
             (strstr(line, " 0 failed, 0 crashed") && (!strstr(line, "blocked") || strstr(line, " 0 blocked"))))
        d.kind = DIAG_OK;
    else if (starts_with(line, "FAIL") || starts_with(line, "CRASH") || starts_with(line, "TIMEOUT") || starts_with(line, "hxide:") || strstr(line, "FAILED") ||
             starts_with(line, "error:") || strstr(line, " error:") || strstr(line, "undefined reference"))
        d.kind = DIAG_ERROR;
    else if (starts_with(line, "warning:") || strstr(line, " warning:"))
        d.kind = DIAG_WARNING;
    return d;
}

/* ---- text ---------------------------------------------------------------------------- */

int textdoc_load(textdoc *d, const char *path) {
    memset(d, 0, sizeof *d);
    if (!(d->text = read_file(path, &d->size))) return -1;
    d->binary = memchr(d->text, 0, d->size) != NULL;
    int cap = 256;
    d->start = xmalloc(sizeof *d->start * (size_t)cap);
    d->start[d->nlines++] = 0;
    for (size_t i = 0; i < d->size; i++) {
        if (d->text[i] != '\n' || i + 1 == d->size) continue;
        if (d->nlines == cap) { cap *= 2; d->start = xrealloc(d->start, sizeof *d->start * (size_t)cap); }
        d->start[d->nlines++] = i + 1;
    }
    return 0;
}

void textdoc_free(textdoc *d) { free(d->text); free(d->start); memset(d, 0, sizeof *d); }

void textdoc_line(const textdoc *d, int i, int tab, buf *out) {
    out->n = 0;
    buf_add(out, "", 0);
    if (i < 0 || i >= d->nlines) return;
    size_t s = d->start[i], e = i + 1 < d->nlines ? d->start[i + 1] : d->size;
    while (e > s && (d->text[e - 1] == '\n' || d->text[e - 1] == '\r')) e--;
    int col = 0;
    for (size_t k = s; k < e; k++) {
        unsigned char c = (unsigned char)d->text[k];
        if (c == '\t') {
            int n = tab - col % tab;
            for (int j = 0; j < n; j++) buf_add(out, " ", 1);
            col += n;
            continue;
        }
        buf_add(out, (const char *)&c, 1);
        if ((c & 0xC0) != 0x80) col++;            /* a column a code point */
    }
}
