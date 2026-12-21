/* util.c -- see util.h. */
#define _XOPEN_SOURCE 700
#include "util.h"

#include <errno.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "plat.h"

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) { fputs("hxide: out of memory\n", stderr); exit(2); }
    return p;
}

void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) { fputs("hxide: out of memory\n", stderr); exit(2); }
    return p;
}

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xmalloc(n), s, n);
}

char *xprintf(const char *fmt, ...) {
    va_list a, b;
    va_start(a, fmt);
    va_copy(b, a);
    int n = vsnprintf(NULL, 0, fmt, a);
    va_end(a);
    char *s = xmalloc((size_t)n + 1);
    vsnprintf(s, (size_t)n + 1, fmt, b);
    va_end(b);
    return s;
}

int starts_with(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }
int ends_with(const char *s, const char *x) {
    size_t a = strlen(s), b = strlen(x);
    return a >= b && !strcmp(s + a - b, x);
}

/* ---- lists ------------------------------------------------------------------- */
void sv_push_own(strv *s, char *str) {
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 8; s->v = xrealloc(s->v, sizeof *s->v * (size_t)s->cap); }
    s->v[s->n++] = str;
}
void sv_push(strv *s, const char *str) { sv_push_own(s, xstrdup(str)); }
void sv_append(strv *s, const strv *from) { for (int i = 0; i < from->n; i++) sv_push(s, from->v[i]); }
void sv_free(strv *s) {
    for (int i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    s->v = NULL; s->n = s->cap = 0;
}
int sv_has(const strv *s, const char *str) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i], str)) return 1;
    return 0;
}
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
void sv_sort(strv *s) { if (s->n > 1) qsort(s->v, (size_t)s->n, sizeof *s->v, cmp_str); }

/* ---- buffers ----------------------------------------------------------------- */
void buf_add(buf *b, const char *d, size_t n) {
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        b->s = xrealloc(b->s, b->cap);
    }
    memcpy(b->s + b->n, d, n);
    b->n += n;
    b->s[b->n] = 0;
}
void buf_adds(buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_addf(buf *b, const char *fmt, ...) {
    va_list a, c;
    va_start(a, fmt);
    va_copy(c, a);
    int n = vsnprintf(NULL, 0, fmt, a);
    va_end(a);
    if (b->n + (size_t)n + 1 > b->cap) {
        b->cap = (b->n + (size_t)n + 1) * 2;
        b->s = xrealloc(b->s, b->cap);
    }
    vsnprintf(b->s + b->n, (size_t)n + 1, fmt, c);
    va_end(c);
    b->n += (size_t)n;
}
void buf_free(buf *b) { free(b->s); b->s = NULL; b->n = b->cap = 0; }

/* ---- words ------------------------------------------------------------------- */
void split_words(const char *s, strv *out) {
    buf w = { 0 };
    int in = 0;
    while (*s) {
        if (*s == ' ' || *s == '\t') {
            if (in) { sv_push(out, w.s ? w.s : ""); w.n = 0; if (w.s) w.s[0] = 0; in = 0; }
            s++;
            continue;
        }
        in = 1;
        if (*s == '\\' && s[1]) { buf_add(&w, s + 1, 1); s += 2; continue; }
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            while (*s && *s != q) {
                if (q == '"' && *s == '\\' && s[1]) s++;
                buf_add(&w, s++, 1);
            }
            if (*s) s++;
            if (!w.s) buf_add(&w, "", 0);   /* "" is a word */
            continue;
        }
        buf_add(&w, s++, 1);
    }
    if (in) sv_push(out, w.s ? w.s : "");
    buf_free(&w);
}

/* ---- files ------------------------------------------------------------------- */
char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    buf b = { 0 };
    char tmp[65536];
    size_t k;
    while ((k = fread(tmp, 1, sizeof tmp, f)) > 0) buf_add(&b, tmp, k);
    fclose(f);
    if (!b.s) buf_add(&b, "", 0);
    if (n) *n = b.n;
    return b.s;
}

int mkdirs(const char *dir) {
    char *p = xstrdup(dir);
    for (char *c = p + 1; *c; c++) {
        if (*c != '/') continue;
        *c = 0;
        if (mkdir(p, 0777) && errno != EEXIST) { free(p); return -1; }
        *c = '/';
    }
    int r = mkdir(p, 0777) && errno != EEXIST ? -1 : 0;
    free(p);
    return r;
}

int mkdirs_for(const char *file) {
    const char *slash = strrchr(file, '/');
    if (!slash) return 0;
    char *d = xprintf("%.*s", (int)(slash - file), file);
    int r = *d ? mkdirs(d) : 0;
    free(d);
    return r;
}

int write_file(const char *path, const char *data, size_t n) {
    if (mkdirs_for(path)) return -1;
    char *tmp = xprintf("%s.tmp%d", path, (int)getpid());   /* written whole, then renamed */
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(tmp); return -1; }
    int ok = fwrite(data, 1, n, f) == n;
    ok &= fclose(f) == 0;
    ok = ok && rename(tmp, path) == 0;
    if (!ok) remove(tmp);
    free(tmp);
    return ok ? 0 : -1;
}

int64_t mtime_ns(const char *path) {
    return px_mtime_ns(path);
}

int is_dir(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

int remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path) ? -1 : 0;
    DIR *d = opendir(path);
    if (!d) return -1;
    int rc = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *p = xprintf("%s/%s", path, e->d_name);
        rc |= remove_tree(p);
        free(p);
    }
    closedir(d);
    return rc || rmdir(path) ? -1 : 0;
}

int walk_files(const char *dir, int (*fn)(const char *path, const struct stat *st, void *ctx), void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int rc = 0;
    struct dirent *e;
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *p = xprintf("%s/%s", dir, e->d_name);
        struct stat st;
        if (!lstat(p, &st)) rc = S_ISDIR(st.st_mode) ? walk_files(p, fn, ctx) : fn(p, &st, ctx);
        free(p);
    }
    closedir(d);
    return rc;
}

int find_in_path(const char *prog) {
    if (strchr(prog, '/')) return px_exe_exists(prog);
    const char *path = getenv("PATH");
    if (!path) return 0;
    char *p = xstrdup(path), *save = NULL, sep[2] = { px_path_list_sep(), 0 };
    int found = 0;
    for (char *d = strtok_r(p, sep, &save); d && !found; d = strtok_r(NULL, sep, &save)) {
        char *f = xprintf("%s/%s", *d ? d : ".", prog);
        found = px_exe_exists(f);
        free(f);
    }
    free(p);
    return found;
}

int stderr_is_tty(void) { return isatty(2); }
