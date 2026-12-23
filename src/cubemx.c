/* cubemx.c -- see cubemx.h */
#define _XOPEN_SOURCE 700
#include "cubemx.h"
#include "json.h"
#include "proj.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MARK "# cubemx"

/* ---- values ---------------------------------------------------------------------------------- */

enum { CFG_ALL, CFG_DEBUG, CFG_RELEASE };
enum { LANG_ALL, LANG_C, LANG_CXX };

typedef struct { char *s; int cfg, lang; } item;
typedef struct { item *v; int n, cap; } items;

static void it_push(items *a, const char *s, int cfg, int lang) {
    if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 16; a->v = xrealloc(a->v, sizeof *a->v * (size_t)a->cap); }
    a->v[a->n].s = xstrdup(s); a->v[a->n].cfg = cfg; a->v[a->n].lang = lang; a->n++;
}
static void it_free(items *a) { for (int i = 0; i < a->n; i++) free(a->v[i].s); free(a->v); memset(a, 0, sizeof *a); }

/* variables: one scope's, copied for a subdirectory's */
typedef struct { strv k, v; } vars;

static int var_find(const vars *s, const char *k) { for (int i = 0; i < s->k.n; i++) if (!strcmp(s->k.v[i], k)) return i; return -1; }
static const char *var_get(const vars *s, const char *k) { int i = var_find(s, k); return i < 0 ? NULL : s->v.v[i]; }
static void var_set(vars *s, const char *k, const char *v) {
    int i = var_find(s, k);
    if (i >= 0) { free(s->v.v[i]); s->v.v[i] = xstrdup(v); return; }
    sv_push(&s->k, k); sv_push(&s->v, v);
}
static void var_unset(vars *s, const char *k) {
    int i = var_find(s, k);
    if (i < 0) return;
    free(s->k.v[i]); free(s->v.v[i]);
    for (int j = i + 1; j < s->k.n; j++) { s->k.v[j - 1] = s->k.v[j]; s->v.v[j - 1] = s->v.v[j]; }
    s->k.n--; s->v.n--;
}
static void vars_copy(vars *to, const vars *from) {
    memset(to, 0, sizeof *to);
    for (int i = 0; i < from->k.n; i++) { sv_push(&to->k, from->k.v[i]); sv_push(&to->v, from->v.v[i]); }
}
static void vars_free(vars *s) { sv_free(&s->k); sv_free(&s->v); }

/* ---- paths -------------------------------------------------------------------------------------- */

/* dir/p with . and .. taken out (without looking at the disk: the files needn't be there) */
static char *path_join(const char *dir, const char *p) {
    char *in = px_is_abs(p) || !dir ? xstrdup(p) : xprintf("%s/%s", dir, p);
    for (char *c = in; *c; c++) if (*c == '\\') *c = '/';
    strv parts = { 0 };
    int abs = in[0] == '/';
    char *drive = NULL;
    char *s = in;
    if (isalpha((unsigned char)s[0]) && s[1] == ':') { drive = xprintf("%c:", s[0]); s += 2; abs = 1; }
    for (char *tok = strtok(s, "/"); tok; tok = strtok(NULL, "/")) {
        if (!strcmp(tok, ".")) continue;
        if (!strcmp(tok, "..") && parts.n && strcmp(parts.v[parts.n - 1], "..")) { free(parts.v[--parts.n]); continue; }
        if (!strcmp(tok, "..") && abs) continue;
        sv_push(&parts, tok);
    }
    buf b = { 0 };
    if (drive) buf_adds(&b, drive);
    if (abs) buf_adds(&b, "/");
    for (int i = 0; i < parts.n; i++) { if (i) buf_adds(&b, "/"); buf_adds(&b, parts.v[i]); }
    if (!b.s) buf_adds(&b, ".");
    sv_free(&parts); free(in); free(drive);
    return b.s;
}

/* p (absolute) relative to root: "Core/Src/main.c", or "../lib/x.c" from outside it */
static char *path_rel(const char *root, const char *p) {
    size_t n = strlen(root);
    if (!strncmp(p, root, n) && p[n] == '/') return xstrdup(p + n + 1);
    if (!strcmp(p, root)) return xstrdup(".");
    buf b = { 0 };
    char *up = xstrdup(root);
    for (;;) {
        char *slash = strrchr(up, '/');
        if (!slash || slash == up) { free(b.s); free(up); return xstrdup(p); }
        *slash = 0;
        buf_adds(&b, "../");
        size_t m = strlen(up);
        if (!strncmp(p, up, m) && p[m] == '/') { buf_adds(&b, p + m + 1); free(up); return b.s; }
    }
}

/* ---- reading CMake: tokens ------------------------------------------------------------------------ */

typedef struct { char *s; int quoted; } arg;
typedef struct { char *name; arg *a; int n; int line; } command;
typedef struct { command *c; int n; } script;

static void script_free(script *s) {
    for (int i = 0; i < s->n; i++) { for (int j = 0; j < s->c[i].n; j++) free(s->c[i].a[j].s); free(s->c[i].a); free(s->c[i].name); }
    free(s->c); memset(s, 0, sizeof *s);
}

/* a [[...]] or [==[...]==] at s: its length to the end (0 if it isn't one); *body and *blen its inside */
static size_t bracket(const char *s, const char **body, size_t *blen) {
    if (s[0] != '[') return 0;
    size_t eq = 0;
    while (s[1 + eq] == '=') eq++;
    if (s[1 + eq] != '[') return 0;
    const char *in = s + 2 + eq;
    for (const char *c = in; *c; c++) {
        if (c[0] != ']') continue;
        size_t k = 0;
        while (k < eq && c[1 + k] == '=') k++;
        if (k == eq && c[1 + eq] == ']') { *body = in; *blen = (size_t)(c - in); return (size_t)(c + 2 + eq - s); }
    }
    return 0;
}

static int parse_script(const char *text, script *out) {
    memset(out, 0, sizeof *out);
    int cap = 0, line = 1;
    const char *s = text;
    while (*s) {
        if (*s == '\n') { line++; s++; continue; }
        if (isspace((unsigned char)*s)) { s++; continue; }
        if (*s == '#') {
            const char *b; size_t bl, n = bracket(s + 1, &b, &bl);
            if (n) { for (const char *c = s; c < s + 1 + n; c++) line += *c == '\n'; s += 1 + n; continue; }
            while (*s && *s != '\n') s++;
            continue;
        }
        if (!isalpha((unsigned char)*s) && *s != '_') return line;
        const char *n0 = s;
        while (isalnum((unsigned char)*s) || *s == '_') s++;
        command c = { 0 };
        c.name = xprintf("%.*s", (int)(s - n0), n0);
        for (char *q = c.name; *q; q++) *q = (char)tolower((unsigned char)*q);
        c.line = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s != '(') { free(c.name); return line; }
        s++;
        int depth = 0, acap = 0;
        for (;;) {
            while (*s && isspace((unsigned char)*s)) { if (*s == '\n') line++; s++; }
            if (!*s) { free(c.name); return line; }
            if (*s == '#') {
                const char *b; size_t bl, n = bracket(s + 1, &b, &bl);
                if (n) { for (const char *q = s; q < s + 1 + n; q++) line += *q == '\n'; s += 1 + n; }
                else while (*s && *s != '\n') s++;
                continue;
            }
            if (*s == ')' && !depth) { s++; break; }
            if (c.n == acap) { acap = acap ? acap * 2 : 8; c.a = xrealloc(c.a, sizeof *c.a * (size_t)acap); }
            buf w = { 0 };
            int quoted = 0;
            if (*s == '(' || *s == ')') {               /* if()'s grouping: a word of its own */
                depth += *s == '(' ? 1 : -1;
                buf_add(&w, s++, 1);
            } else if (*s == '"') {
                quoted = 1;
                s++;
                while (*s && *s != '"') {
                    if (*s == '\\' && s[1]) {
                        char e = s[1];
                        if (e == 'n') buf_adds(&w, "\n");
                        else if (e == 't') buf_adds(&w, "\t");
                        else if (e == '\n') line++;   /* a line continued */
                        else if (e == '$' || e == '\\' || e == '"' || e == ';') { if (e == '$' || e == ';') buf_adds(&w, "\\"); buf_add(&w, &e, 1); }
                        else { buf_adds(&w, "\\"); buf_add(&w, &e, 1); }
                        s += 2;
                        continue;
                    }
                    if (*s == '\n') line++;
                    buf_add(&w, s++, 1);
                }
                if (*s) s++;
                if (!w.s) buf_adds(&w, "");
            } else {
                const char *b; size_t bl, n = bracket(s, &b, &bl);
                if (n) { quoted = 2; buf_add(&w, b, bl); if (!w.s) buf_adds(&w, ""); s += n; }
                else {
                    int gen = 0;                        /* inside $<...>: ( and ) are text */
                    while (*s && (gen || (!isspace((unsigned char)*s) && *s != '(' && *s != ')' && *s != '#'))) {
                        if (s[0] == '$' && s[1] == '<') gen++;
                        else if (*s == '>' && gen) gen--;
                        if (*s == '\\' && s[1]) { buf_add(&w, s, 2); s += 2; continue; }
                        if (*s == '"') {                /* a quote inside an unquoted word: as it is */
                            buf_add(&w, s++, 1);
                            while (*s && *s != '"') buf_add(&w, s++, 1);
                            if (*s) buf_add(&w, s++, 1);
                            continue;
                        }
                        buf_add(&w, s++, 1);
                    }
                }
            }
            c.a[c.n].s = w.s; c.a[c.n].quoted = quoted; c.n++;
        }
        if (out->n == cap) { cap = cap ? cap * 2 : 32; out->c = xrealloc(out->c, sizeof *out->c * (size_t)cap); }
        out->c[out->n++] = c;
    }
    return 0;
}

/* ---- reading CMake: evaluating ---------------------------------------------------------------------- */

enum { K_EXE, K_LIB, K_OBJ, K_IFACE };

typedef struct {
    char *name;
    int kind;
    items src, inc, def, opt, lopt, ldir, lib;
    vars at;          /* an executable: the variables of the directory that made it, as it ended (the toolchain's) */
    int have_at;
    char *dir;        /* where it was made */
} tgt;

typedef struct {
    vars v;
    tgt *t; int nt, tcap;
    items dir_inc, dir_def, dir_opt, dir_ldir, dir_lib;   /* include_directories() and the like: every program's */
    char *toolchain;  /* the top's toolchain file, loaded at project() */
    strv *notes;
    char *root;       /* where the import is (paths in notes are relative to it) */
    int depth;
} rd;

static void note(rd *r, const char *file, int line, const char *fmt, ...) __attribute__((format(HX_PRINTF, 4, 5)));
static void note(rd *r, const char *file, int line, const char *fmt, ...) {
    char msg[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    char *rel = path_rel(r->root, file);
    char *n = xprintf("%s:%d: %s", rel, line, msg);
    if (!sv_has(r->notes, n)) sv_push(r->notes, n);
    free(n); free(rel);
}

static tgt *find_tgt(rd *r, const char *name) { for (int i = 0; i < r->nt; i++) if (!strcmp(r->t[i].name, name)) return &r->t[i]; return NULL; }

/* ${VAR} (nested: ${A_${B}}) and $ENV{VAR} in s */
static char *expand(rd *r, const char *s) {
    char *cur = xstrdup(s);
    for (int guard = 0; guard < 100; guard++) {
        char *open = NULL;
        for (char *c = cur; *c; c++) {                  /* the innermost: a ${ or $ENV{ with no ${ after it before its } */
            if (c[0] == '\\' && c[1]) { c++; continue; }
            if (c[0] == '$' && c[1] == '{') open = c;
            else if (!strncmp(c, "$ENV{", 5)) open = c;
            else if (*c == '}' && open) break;
        }
        if (!open) break;
        int env = open[1] == 'E';
        char *name = open + (env ? 5 : 2);
        char *close = strchr(name, '}');
        if (!close) break;
        char *key = xprintf("%.*s", (int)(close - name), name);
        const char *val = env ? getenv(key) : var_get(&r->v, key);
        char *next = xprintf("%.*s%s%s", (int)(open - cur), cur, val ? val : "", close + 1);
        free(key); free(cur);
        cur = next;
    }
    /* \$ and \; kept from quoted words: now plain */
    char *o = cur;
    for (char *c = cur; *c; c++) { if (c[0] == '\\' && (c[1] == '$' || c[1] == ';')) c++; *o++ = *c; }
    *o = 0;
    return cur;
}

/* a command's words with variables in, unquoted ones split at ; (not inside $<...>) */
static void words(rd *r, const command *c, int from, strv *out) {
    for (int i = from; i < c->n; i++) {
        char *e = c->a[i].quoted == 2 ? xstrdup(c->a[i].s) : expand(r, c->a[i].s);
        if (c->a[i].quoted) { sv_push(out, e); free(e); continue; }
        int gen = 0;
        char *w = e;
        for (char *p = e;; p++) {
            if (p[0] == '$' && p[1] == '<') gen++;
            else if (*p == '>' && gen) gen--;
            if (!*p || (*p == ';' && !gen)) {
                char end = *p;
                *p = 0;
                if (*w) sv_push(out, w);
                if (!end) break;
                w = p + 1;
            }
        }
        free(e);
    }
}

static int is_false_const(const char *v) {
    static const char *const f[] = { "0", "OFF", "NO", "FALSE", "N", "IGNORE", "NOTFOUND", "", NULL };
    for (int i = 0; f[i]; i++) if (!strcasecmp(v, f[i])) return 1;
    return ends_with(v, "-NOTFOUND");
}
static int is_true_const(const char *v) {
    static const char *const t[] = { "1", "ON", "YES", "TRUE", "Y", NULL };
    for (int i = 0; t[i]; i++) if (!strcasecmp(v, t[i])) return 1;
    char *end;
    double d = strtod(v, &end);
    return *v && !*end && d != 0;
}
static int truthy(rd *r, const char *w) {
    if (is_true_const(w)) return 1;
    if (is_false_const(w)) return 0;
    const char *v = var_get(&r->v, w);
    return v && !is_false_const(v);
}
static const char *operand(rd *r, const char *w) { const char *v = var_get(&r->v, w); return v ? v : w; }

/* if()'s condition: NOT, AND, OR, ( ), DEFINED, and the comparisons CubeMX's files use. -1: not understood */
static int cond(rd *r, const strv *w, int *i, int lvl) {
    int val;
    if (lvl == 0) {                                     /* OR */
        val = cond(r, w, i, 1);
        while (val >= 0 && *i < w->n && !strcmp(w->v[*i], "OR")) { (*i)++; int b = cond(r, w, i, 1); if (b < 0) return -1; val = val || b; }
        return val;
    }
    if (lvl == 1) {                                     /* AND */
        val = cond(r, w, i, 2);
        while (val >= 0 && *i < w->n && !strcmp(w->v[*i], "AND")) { (*i)++; int b = cond(r, w, i, 2); if (b < 0) return -1; val = val && b; }
        return val;
    }
    if (*i >= w->n) return -1;
    const char *t = w->v[*i];
    if (!strcmp(t, "NOT")) { (*i)++; int b = cond(r, w, i, 2); return b < 0 ? -1 : !b; }
    if (!strcmp(t, "(")) {
        (*i)++;
        val = cond(r, w, i, 0);
        if (*i >= w->n || strcmp(w->v[*i], ")")) return -1;
        (*i)++;
        return val;
    }
    if (!strcmp(t, "DEFINED")) { if (++(*i) >= w->n) return -1; return var_get(&r->v, w->v[(*i)++]) != NULL; }
    if (*i + 1 < w->n) {
        const char *op = w->v[*i + 1];
        static const char *const ops[] = { "STREQUAL", "EQUAL", "LESS", "GREATER", "LESS_EQUAL", "GREATER_EQUAL", NULL };
        for (int k = 0; ops[k]; k++) {
            if (strcmp(op, ops[k])) continue;
            if (*i + 2 >= w->n) return -1;
            const char *a = operand(r, t), *b = operand(r, w->v[*i + 2]);
            *i += 3;
            if (k == 0) return !strcmp(a, b);
            double x = atof(a), y = atof(b);
            return k == 1 ? x == y : k == 2 ? x < y : k == 3 ? x > y : k == 4 ? x <= y : x >= y;
        }
        if (!strcmp(op, "MATCHES") || starts_with(op, "VERSION_") || !strcmp(op, "IN_LIST") || !strcmp(op, "STRLESS")) return -1;
    }
    if (!strcmp(t, "EXISTS") || !strcmp(t, "COMMAND") || !strcmp(t, "TARGET") || !strcmp(t, "POLICY")) {
        if (++(*i) >= w->n) return -1;
        const char *x = w->v[(*i)++];
        if (!strcmp(t, "TARGET")) return find_tgt(r, x) != NULL;
        if (!strcmp(t, "EXISTS")) return access(x, F_OK) == 0;
        return -1;
    }
    (*i)++;
    return truthy(r, t);
}

/* one item of a list, generator expressions read: 0 with *s, *cfg, *lang; -1 if it's for nothing
   hxide builds (another config, the install interface); -2 if it isn't understood */
static int genex(const char *in, char **s, int *cfg, int *lang) {
    *cfg = CFG_ALL; *lang = LANG_ALL;
    char *cur = xstrdup(in);
    for (int guard = 0; guard < 8 && starts_with(cur, "$<"); guard++) {
        size_t n = strlen(cur);
        if (cur[n - 1] != '>') break;
        char *body = xprintf("%.*s", (int)(n - 3), cur + 2);     /* inside $< ... > */
        char *rest = NULL;
        if (starts_with(body, "BUILD_INTERFACE:")) rest = xstrdup(body + 16);
        else if (starts_with(body, "INSTALL_INTERFACE:")) { free(body); free(cur); return -1; }
        else if (starts_with(body, "$<")) {             /* $<$<COND>:value> */
            int depth = 0; char *c = body;
            for (; *c; c++) { if (c[0] == '$' && c[1] == '<') depth++; else if (*c == '>' && --depth == 0) break; }
            if (!*c || c[1] != ':') { free(body); break; }
            char *condition = xprintf("%.*s", (int)(c - body - 2), body + 2);   /* between $< and > */
            rest = xstrdup(c + 2);
            int neg = 0;
            if (starts_with(condition, "NOT:$<") && ends_with(condition, ">")) {
                char *inner = xprintf("%.*s", (int)(strlen(condition) - 7), condition + 6);
                free(condition); condition = inner; neg = 1;
            }
            int ok = 1;
            if (starts_with(condition, "CONFIG:")) {
                strv names = { 0 };
                char *list = xstrdup(condition + 7);
                for (char *t = strtok(list, ","); t; t = strtok(NULL, ",")) sv_push(&names, t);
                int d = 0, rl = 0;
                for (int k = 0; k < names.n; k++) {
                    if (!strcasecmp(names.v[k], "Debug")) d = 1;
                    else if (!strcasecmp(names.v[k], "Release") || !strcasecmp(names.v[k], "MinSizeRel")) rl = 1;
                }
                if (neg) { d = !d; rl = !rl; }
                sv_free(&names); free(list);
                if (d && rl) *cfg = CFG_ALL;
                else if (d) *cfg = CFG_DEBUG;
                else if (rl) *cfg = CFG_RELEASE;
                else { free(condition); free(rest); free(body); free(cur); return -1; }
            } else if (starts_with(condition, "COMPILE_LANGUAGE:") && !neg) {
                const char *l = condition + 17;
                if (!strcmp(l, "C")) *lang = LANG_C;
                else if (!strcmp(l, "CXX")) *lang = LANG_CXX;
                else if (!strcmp(l, "ASM")) { free(condition); free(rest); free(body); free(cur); return -1; }
                else ok = 0;
            } else ok = 0;
            free(condition);
            if (!ok) { free(rest); free(body); free(cur); return -2; }
        } else { free(body); free(cur); return -2; }
        free(body); free(cur);
        cur = rest;
    }
    if (strstr(cur, "$<")) { free(cur); return -2; }
    *s = cur;
    return 0;
}

/* list items into a, with paths made absolute from dir when it's given */
static void add_items(rd *r, items *a, const strv *w, int from, const char *dir, const char *file, int line) {
    for (int i = from; i < w->n; i++) {
        char *s; int cfg, lang;
        int g = genex(w->v[i], &s, &cfg, &lang);
        if (g == -2) { note(r, file, line, "left out %s: a generator expression the import doesn't read", w->v[i]); continue; }
        if (g < 0) continue;
        if (!*s) { free(s); continue; }
        char *v = dir ? path_join(dir, s) : xstrdup(s);
        it_push(a, v, cfg, lang);
        free(v); free(s);
    }
}

static int eval_file(rd *r, const char *file, int in_scope);

static char *find_toolchain(const char *top);

/* at project(): the toolchain file of its folder (a core of its own: CM7/cmake/...), else the top's,
   once in each scope */
static void load_toolchain(rd *r, const char *dir) {
    char *own = dir ? find_toolchain(dir) : NULL;
    const char *t = own ? own : r->toolchain;
    const char *done = var_get(&r->v, "HXIDE_TOOLCHAIN_LOADED");
    if (t && !(done && !strcmp(done, t))) {
        var_set(&r->v, "HXIDE_TOOLCHAIN_LOADED", t);
        eval_file(r, t, 1);
    }
    free(own);
}

static tgt *new_tgt(rd *r, const char *name, int kind, const char *dir) {
    if (r->nt == r->tcap) { r->tcap = r->tcap ? r->tcap * 2 : 8; r->t = xrealloc(r->t, sizeof *r->t * (size_t)r->tcap); }
    tgt *t = &r->t[r->nt++];
    memset(t, 0, sizeof *t);
    t->name = xstrdup(name); t->kind = kind; t->dir = xstrdup(dir);
    return t;
}

static int is_vis(const char *w) { return !strcmp(w, "PRIVATE") || !strcmp(w, "PUBLIC") || !strcmp(w, "INTERFACE"); }

static void run_command(rd *r, const command *c, const char *file) {
    const char *n = c->name;
    const char *dir = var_get(&r->v, "CMAKE_CURRENT_SOURCE_DIR");
    strv w = { 0 };
    words(r, c, 0, &w);
    if (!strcmp(n, "set")) {
        if (!w.n) goto done;
        int end = w.n;
        for (int i = 1; i < w.n; i++) if (!strcmp(w.v[i], "CACHE") || !strcmp(w.v[i], "PARENT_SCOPE")) { end = i; break; }
        if (end == 1) { var_unset(&r->v, w.v[0]); goto done; }
        buf b = { 0 };
        for (int i = 1; i < end; i++) { if (i > 1) buf_adds(&b, ";"); buf_adds(&b, w.v[i]); }
        if (end < w.n && !strcmp(w.v[end], "CACHE") && var_get(&r->v, w.v[0])) { buf_free(&b); goto done; }   /* a cache value doesn't replace one that's set */
        var_set(&r->v, w.v[0], b.s ? b.s : "");
        buf_free(&b);
    } else if (!strcmp(n, "unset")) {
        if (w.n) var_unset(&r->v, w.v[0]);
    } else if (!strcmp(n, "option")) {
        if (w.n >= 1 && !var_get(&r->v, w.v[0])) var_set(&r->v, w.v[0], w.n >= 3 ? w.v[2] : "OFF");
    } else if (!strcmp(n, "list")) {
        if (w.n < 2) goto done;
        const char *old = var_get(&r->v, w.v[1]);
        strv cur = { 0 };
        if (old && *old) { char *o = xstrdup(old); for (char *t = strtok(o, ";"); t; t = strtok(NULL, ";")) sv_push(&cur, t); free(o); }
        if (!strcmp(w.v[0], "APPEND")) { for (int i = 2; i < w.n; i++) sv_push(&cur, w.v[i]); }
        else if (!strcmp(w.v[0], "PREPEND")) {
            strv nw = { 0 };
            for (int i = 2; i < w.n; i++) sv_push(&nw, w.v[i]);
            sv_append(&nw, &cur); sv_free(&cur); cur = nw;
        } else if (!strcmp(w.v[0], "REMOVE_ITEM")) {
            strv nw = { 0 };
            for (int i = 0; i < cur.n; i++) { int drop = 0; for (int k = 2; k < w.n; k++) drop |= !strcmp(cur.v[i], w.v[k]); if (!drop) sv_push(&nw, cur.v[i]); }
            sv_free(&cur); cur = nw;
        } else { note(r, file, c->line, "list(%s) isn't read by the import", w.v[0]); sv_free(&cur); goto done; }
        buf b = { 0 };
        for (int i = 0; i < cur.n; i++) { if (i) buf_adds(&b, ";"); buf_adds(&b, cur.v[i]); }
        var_set(&r->v, w.v[1], b.s ? b.s : "");
        buf_free(&b); sv_free(&cur);
    } else if (!strcmp(n, "project")) {
        if (!w.n) goto done;
        var_set(&r->v, "PROJECT_NAME", w.v[0]);
        if (!var_get(&r->v, "CMAKE_PROJECT_NAME")) var_set(&r->v, "CMAKE_PROJECT_NAME", w.v[0]);
        load_toolchain(r, dir);
    } else if (!strcmp(n, "include")) {
        if (!w.n) goto done;
        const char *x = w.v[0];
        if (!strchr(x, '/') && !ends_with(x, ".cmake")) goto done;     /* one of CMake's own modules */
        char *p = path_join(dir, x);
        if (access(p, F_OK)) { if (!(w.n > 1 && !strcmp(w.v[1], "OPTIONAL"))) note(r, file, c->line, "include(%s): no such file", x); }
        else {
            if (r->toolchain && !strcmp(p, r->toolchain)) var_set(&r->v, "HXIDE_TOOLCHAIN_LOADED", p);   /* not again at project() */
            eval_file(r, p, 1);
        }
        free(p);
    } else if (!strcmp(n, "add_subdirectory")) {
        if (!w.n) goto done;
        char *sub = path_join(dir, w.v[0]);
        char *f = xprintf("%s/CMakeLists.txt", sub);
        if (access(f, F_OK)) note(r, file, c->line, "add_subdirectory(%s): it has no CMakeLists.txt", w.v[0]);
        else {
            vars saved; vars_copy(&saved, &r->v);
            var_set(&r->v, "CMAKE_CURRENT_SOURCE_DIR", sub);
            var_set(&r->v, "CMAKE_CURRENT_LIST_DIR", sub);
            eval_file(r, f, 0);
            vars_free(&r->v); r->v = saved;
        }
        free(f); free(sub);
    } else if (!strcmp(n, "add_executable") || !strcmp(n, "add_library")) {
        if (!w.n) goto done;
        int kind = n[4] == 'e' ? K_EXE : K_LIB, i = 1;
        for (; i < w.n; i++) {
            const char *k = w.v[i];
            if (!strcmp(k, "INTERFACE")) kind = K_IFACE;
            else if (!strcmp(k, "OBJECT")) kind = K_OBJ;
            else if (!strcmp(k, "STATIC") || !strcmp(k, "WIN32") || !strcmp(k, "EXCLUDE_FROM_ALL")) {}
            else if (!strcmp(k, "SHARED") || !strcmp(k, "MODULE")) note(r, file, c->line, "%s is a shared library: its sources are built into the program instead", w.v[0]);
            else if (!strcmp(k, "ALIAS") || !strcmp(k, "IMPORTED")) { note(r, file, c->line, "%s(%s %s) isn't read by the import", n, w.v[0], k); goto done; }
            else break;
        }
        if (find_tgt(r, w.v[0])) { note(r, file, c->line, "%s is made twice", w.v[0]); goto done; }
        tgt *t = new_tgt(r, w.v[0], kind, dir);
        add_items(r, &t->src, &w, i, dir, file, c->line);
    } else if (starts_with(n, "target_")) {
        if (!w.n) goto done;
        tgt *t = find_tgt(r, w.v[0]);
        const char *what = n + 7;
        if (!t) { note(r, file, c->line, "%s(%s): no such target", n, w.v[0]); goto done; }
        strv rest = { 0 };
        int cfg_next = CFG_ALL;
        for (int i = 1; i < w.n; i++) {
            const char *k = w.v[i];
            if (is_vis(k) || !strcmp(k, "SYSTEM") || !strcmp(k, "BEFORE") || !strcmp(k, "AFTER")) continue;
            if (!strcmp(what, "link_libraries")) {
                if (!strcmp(k, "debug")) { cfg_next = CFG_DEBUG; continue; }
                if (!strcmp(k, "optimized")) { cfg_next = CFG_RELEASE; continue; }
                if (!strcmp(k, "general")) continue;
                if (cfg_next != CFG_ALL) { char *g = xprintf("$<$<CONFIG:%s>:%s>", cfg_next == CFG_DEBUG ? "Debug" : "Release", k); sv_push(&rest, g); free(g); cfg_next = CFG_ALL; continue; }
            }
            sv_push(&rest, k);
        }
        if (!strcmp(what, "sources")) add_items(r, &t->src, &rest, 0, dir, file, c->line);
        else if (!strcmp(what, "include_directories")) add_items(r, &t->inc, &rest, 0, dir, file, c->line);
        else if (!strcmp(what, "compile_definitions")) add_items(r, &t->def, &rest, 0, NULL, file, c->line);
        else if (!strcmp(what, "compile_options")) add_items(r, &t->opt, &rest, 0, NULL, file, c->line);
        else if (!strcmp(what, "link_options")) add_items(r, &t->lopt, &rest, 0, NULL, file, c->line);
        else if (!strcmp(what, "link_directories")) add_items(r, &t->ldir, &rest, 0, dir, file, c->line);
        else if (!strcmp(what, "link_libraries")) add_items(r, &t->lib, &rest, 0, NULL, file, c->line);
        else if (!strcmp(what, "compile_features") || !strcmp(what, "precompile_headers")) {}
        else note(r, file, c->line, "%s isn't read by the import", n);
        sv_free(&rest);
    } else if (!strcmp(n, "include_directories")) {
        strv rest = { 0 };
        for (int i = 0; i < w.n; i++) if (strcmp(w.v[i], "SYSTEM") && strcmp(w.v[i], "BEFORE") && strcmp(w.v[i], "AFTER")) sv_push(&rest, w.v[i]);
        add_items(r, &r->dir_inc, &rest, 0, dir, file, c->line);
        sv_free(&rest);
    } else if (!strcmp(n, "add_compile_definitions")) add_items(r, &r->dir_def, &w, 0, NULL, file, c->line);
    else if (!strcmp(n, "add_definitions") || !strcmp(n, "add_compile_options")) add_items(r, &r->dir_opt, &w, 0, NULL, file, c->line);
    else if (!strcmp(n, "link_directories")) add_items(r, &r->dir_ldir, &w, 0, dir, file, c->line);
    else if (!strcmp(n, "link_libraries")) add_items(r, &r->dir_lib, &w, 0, NULL, file, c->line);
    else if (!strcmp(n, "add_custom_command") || !strcmp(n, "add_custom_target"))
        note(r, file, c->line, "%s: a build step of its own, which hxide doesn't run (objcopy to .hex or .bin: a [package] can do it)", n);
    else if (!strcmp(n, "find_package") || !strcmp(n, "file") || !strcmp(n, "configure_file") || !strcmp(n, "string") ||
             !strcmp(n, "get_filename_component") || !strcmp(n, "function") || !strcmp(n, "macro") || !strcmp(n, "foreach") ||
             !strcmp(n, "while") || !strcmp(n, "externalproject_add") || !strcmp(n, "execute_process"))
        note(r, file, c->line, "%s() isn't read by the import", n);
    else if (!strcmp(n, "cmake_minimum_required") || !strcmp(n, "enable_language") || !strcmp(n, "message") ||
             !strcmp(n, "set_target_properties") || !strcmp(n, "set_property") || !strcmp(n, "set_source_files_properties") ||
             !strcmp(n, "cmake_policy") || !strcmp(n, "mark_as_advanced") || !strcmp(n, "endfunction") || !strcmp(n, "endmacro") ||
             !strcmp(n, "endforeach") || !strcmp(n, "endwhile") || !strcmp(n, "return") || !strcmp(n, "cmake_path")) {}
    else note(r, file, c->line, "%s() isn't read by the import", n);
done:
    sv_free(&w);
}

typedef struct { int active, taken, outer; } ifs;

/* a file's commands, in this scope */
static int eval_file(rd *r, const char *file, int in_scope) {
    (void)in_scope;
    if (++r->depth > 32) { r->depth--; note(r, file, 1, "included too deeply"); return -1; }
    char *text = read_file(file, NULL);
    if (!text) { note(r, file, 1, "can't read it"); r->depth--; return -1; }
    script s;
    int bad = parse_script(text, &s);
    free(text);
    if (bad) { note(r, file, bad, "can't read the CMake here: the rest of the file is left out"); }
    char *list_dir = path_join(NULL, file);
    char *slash = strrchr(list_dir, '/');
    if (slash) *slash = 0;
    char *saved_list = var_get(&r->v, "CMAKE_CURRENT_LIST_DIR") ? xstrdup(var_get(&r->v, "CMAKE_CURRENT_LIST_DIR")) : NULL;
    var_set(&r->v, "CMAKE_CURRENT_LIST_DIR", list_dir);
    ifs st[64];
    int sp = 0;
    int first_tgt = r->nt;
    for (int i = 0; i < s.n; i++) {
        const command *c = &s.c[i];
        int on = !sp || st[sp - 1].active;
        if (!strcmp(c->name, "if") || !strcmp(c->name, "elseif") || !strcmp(c->name, "else") || !strcmp(c->name, "endif")) {
            if (!strcmp(c->name, "endif")) { if (sp) sp--; continue; }
            if (!strcmp(c->name, "else")) { if (sp) { st[sp - 1].active = st[sp - 1].outer && !st[sp - 1].taken; st[sp - 1].taken = 1; } continue; }
            int outer = !strcmp(c->name, "if") ? on : (sp ? st[sp - 1].outer : 1);
            int already = !strcmp(c->name, "elseif") && sp ? st[sp - 1].taken : 0;
            int val = 0;
            if (outer && !already) {
                strv w = { 0 };
                words(r, c, 0, &w);
                int k = 0;
                val = cond(r, &w, &k, 0);
                if (val < 0 || k != w.n) {
                    buf b = { 0 };
                    for (int j = 0; j < w.n; j++) { if (j) buf_adds(&b, " "); buf_adds(&b, w.v[j]); }
                    note(r, file, c->line, "%s(%s): not understood, taken as false", c->name, b.s ? b.s : "");
                    buf_free(&b);
                    val = 0;
                }
                sv_free(&w);
            }
            if (!strcmp(c->name, "if")) {
                if (sp == 64) continue;
                st[sp].outer = outer; st[sp].active = outer && val; st[sp].taken = outer && val; sp++;
            } else if (sp) {
                st[sp - 1].active = outer && !already && val;
                if (st[sp - 1].active) st[sp - 1].taken = 1;
            }
            continue;
        }
        if (on) run_command(r, c, file);
    }
    /* executables made here keep this directory's variables (its toolchain's flags) */
    for (int i = first_tgt; i < r->nt; i++) {
        if (r->t[i].kind != K_EXE || r->t[i].have_at) continue;
        vars_copy(&r->t[i].at, &r->v);
        r->t[i].have_at = 1;
    }
    if (saved_list) var_set(&r->v, "CMAKE_CURRENT_LIST_DIR", saved_list); else var_unset(&r->v, "CMAKE_CURRENT_LIST_DIR");
    free(saved_list); free(list_dir);
    script_free(&s);
    r->depth--;
    return 0;
}

/* the toolchain file: CMakePresets.json's toolchainFile, else cmake/gcc-arm-none-eabi.cmake (or another
   .cmake file in cmake/ that names a compiler) */
static char *find_toolchain(const char *top) {
    char *presets = xprintf("%s/CMakePresets.json", top);
    char *text = read_file(presets, NULL);
    free(presets);
    char *found = NULL;
    if (text) {
        json *j = json_parse(text, strlen(text));
        const json *list = j ? json_get(j, "configurePresets") : NULL;
        for (int i = 0; i < json_len(list) && !found; i++) {
            const char *tf = json_str(json_get(json_at(list, i), "toolchainFile"), NULL);
            if (!tf) continue;
            char *t = xstrdup(tf);
            char *sd = strstr(t, "${sourceDir}");
            char *p;
            if (sd) { p = xprintf("%.*s%s%s", (int)(sd - t), t, top, sd + 12); }
            else p = xstrdup(t);
            char *abs = path_join(top, p);
            if (!access(abs, F_OK)) found = abs; else free(abs);
            free(p); free(t);
        }
        json_free(j);
        free(text);
    }
    if (found) return found;
    char *def = xprintf("%s/cmake/gcc-arm-none-eabi.cmake", top);
    if (!access(def, F_OK)) return def;
    free(def);
    char *cm = xprintf("%s/cmake", top);
    DIR *d = opendir(cm);
    if (d) {
        struct dirent *e;
        strv names = { 0 };
        while ((e = readdir(d))) if (ends_with(e->d_name, ".cmake")) sv_push(&names, e->d_name);
        closedir(d);
        sv_sort(&names);
        for (int i = 0; i < names.n && !found; i++) {
            char *p = xprintf("%s/%s", cm, names.v[i]);
            char *t = read_file(p, NULL);
            if (t && strstr(t, "CMAKE_C_COMPILER")) found = p; else free(p);
            free(t);
        }
        sv_free(&names);
    }
    free(cm);
    return found;
}

static void rd_free(rd *r) {
    for (int i = 0; i < r->nt; i++) {
        tgt *t = &r->t[i];
        free(t->name); free(t->dir);
        it_free(&t->src); it_free(&t->inc); it_free(&t->def); it_free(&t->opt); it_free(&t->lopt); it_free(&t->ldir); it_free(&t->lib);
        if (t->have_at) vars_free(&t->at);
    }
    free(r->t);
    it_free(&r->dir_inc); it_free(&r->dir_def); it_free(&r->dir_opt); it_free(&r->dir_ldir); it_free(&r->dir_lib);
    vars_free(&r->v);
    free(r->toolchain); free(r->root);
}

/* read top/CMakeLists.txt as a top level */
static void read_project(rd *r, const char *top, const char *root, strv *notes) {
    memset(r, 0, sizeof *r);
    r->notes = notes;
    r->root = xstrdup(root);
    r->toolchain = find_toolchain(top);
    var_set(&r->v, "CMAKE_SOURCE_DIR", top);
    var_set(&r->v, "CMAKE_CURRENT_SOURCE_DIR", top);
    var_set(&r->v, "PROJECT_SOURCE_DIR", top);
    var_set(&r->v, "CMAKE_BINARY_DIR", "build");
    var_set(&r->v, "CMAKE_CURRENT_BINARY_DIR", "build");
    var_set(&r->v, "CMAKE_BUILD_TYPE", "Debug");
    char *f = xprintf("%s/CMakeLists.txt", top);
    eval_file(r, f, 0);
    free(f);
}

/* ---- one program, as hxide's keys ---------------------------------------------------------------------- */

typedef struct {
    char *name;          /* the program (CMake's target) */
    char *tname;         /* its [target] */
    char *out;           /* name = : the program's file name */
    char *cc, *cxx, *std_c, *std_cxx;
    strv cflags, cxxflags, ldflags, defines, incdir, libs, source;
    strv cfg_cflags[3], cfg_defines[3], cfg_ldflags[3], cfg_libs[3];
    strv folders, exclude;
    strv app;            /* folders of the program's own sources (not a library's): files of yours, never excluded */
    int mcore;           /* N of -mcpu=cortex-mN: the main core comes first */
    int any_cxx;
} prog;

static void prog_free(prog *p) {
    free(p->name); free(p->tname); free(p->out); free(p->cc); free(p->cxx); free(p->std_c); free(p->std_cxx);
    sv_free(&p->cflags); sv_free(&p->cxxflags); sv_free(&p->ldflags); sv_free(&p->defines); sv_free(&p->incdir);
    sv_free(&p->libs); sv_free(&p->source); sv_free(&p->folders); sv_free(&p->exclude); sv_free(&p->app);
    for (int i = 0; i < 3; i++) { sv_free(&p->cfg_cflags[i]); sv_free(&p->cfg_defines[i]); sv_free(&p->cfg_ldflags[i]); sv_free(&p->cfg_libs[i]); }
}

static void push_new(strv *s, const char *w) { if (!sv_has(s, w)) sv_push(s, w); }

/* a flag that takes the next word with it: kept as one, "-T\x1fpath" */
static int takes_arg(const char *w) {
    static const char *const a[] = { "-T", "-L", "-I", "-include", "-isystem", "-x", "-Xlinker", "-u", "-e", "-MF", "-o", NULL };
    for (int i = 0; a[i]; i++) if (!strcmp(w, a[i])) return 1;
    return 0;
}
static void flag_words(const char *s, strv *out) {
    strv w = { 0 };
    split_words(s ? s : "", &w);
    for (int i = 0; i < w.n; i++) {
        if (takes_arg(w.v[i]) && i + 1 < w.n) { char *j = xprintf("%s\x1f%s", w.v[i], w.v[i + 1]); sv_push(out, j); free(j); i++; }
        else sv_push(out, w.v[i]);
    }
    sv_free(&w);
}

/* a path in a flag, absolute (from CMake) to relative to the root */
static char *rel_flag_path(const char *root, const char *base, const char *p) {
    char *a = path_join(base, p);
    char *r = path_rel(root, a);
    free(a);
    return r;
}

/* CubeMX's GCC flags as the bundled clang takes them (clang: 1), or as they are */
static void add_flag(prog *p, strv *to, const char *w, const char *root, const char *top, int clang, int link, strv *notes) {
    if (starts_with(w, "-T\x1f") || (starts_with(w, "-T") && w[2] && w[2] != '\x1f')) {
        const char *path = w[2] == '\x1f' ? w + 3 : w + 2;
        char *r = rel_flag_path(root, top, path);
        char *j = xprintf("-T\x1f%s", r);
        push_new(to, j); free(j); free(r);
        return;
    }
    if (starts_with(w, "-L\x1f") || (starts_with(w, "-L") && w[2] && w[2] != '\x1f')) {
        const char *path = w[2] == '\x1f' ? w + 3 : w + 2;
        char *r = rel_flag_path(root, top, path);
        char *j = xprintf("-L%s", r);
        push_new(to, j); free(j); free(r);
        return;
    }
    if (starts_with(w, "-Wl,-Map=")) {                  /* beside the build, not in the project's folder */
        const char *m = w + 9;
        const char *b = strrchr(m, '/');
        char *j = xprintf("-Wl,-Map=build/%s", b ? b + 1 : m);
        push_new(to, j); free(j);
        return;
    }
    if (clang) {
        if (!strcmp(w, "--specs=nano.specs") || !strcmp(w, "-specs=nano.specs")) return;   /* the runtimes' C library is newlib-nano */
        if (!strcmp(w, "--specs=nosys.specs") || !strcmp(w, "-specs=nosys.specs")) { push_new(&p->libs, "nosys"); return; }
        if (starts_with(w, "--specs=") || starts_with(w, "-specs=")) {
            char *n = xprintf("%s: GCC's specs, which clang doesn't take: left out", w);
            push_new(notes, n); free(n);
            return;
        }
        if (!strcmp(w, "-fcyclomatic-complexity")) return;
        if (link && !strcmp(w, "-Wl,--print-memory-usage")) { push_new(to, w); return; }
    }
    push_new(to, w);
}

static int cortex_m(const strv *flags) {
    for (int i = 0; i < flags->n; i++)
        if (starts_with(flags->v[i], "-mcpu=cortex-m")) return atoi(flags->v[i] + 14) * 10 + (strstr(flags->v[i], "plus") ? 1 : 0) + 1;
    return 0;
}

static int good_tname(const char *s) {
    if (!*s) return 0;
    for (const char *c = s; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("_-.+", *c)) return 0;
    return 1;
}

/* reach every library an executable links: their sources, includes, defines and options are the program's */
static void gather(rd *r, tgt *t, strv *seen, items *src, items *inc, items *def, items *opt, items *lopt, items *ldir, strv *libs, items *libitems) {
    if (sv_has(seen, t->name)) return;
    sv_push(seen, t->name);
    for (int i = 0; i < t->src.n; i++) it_push(src, t->src.v[i].s, t->src.v[i].cfg, t->src.v[i].lang);
    for (int i = 0; i < t->inc.n; i++) it_push(inc, t->inc.v[i].s, t->inc.v[i].cfg, t->inc.v[i].lang);
    for (int i = 0; i < t->def.n; i++) it_push(def, t->def.v[i].s, t->def.v[i].cfg, t->def.v[i].lang);
    for (int i = 0; i < t->opt.n; i++) it_push(opt, t->opt.v[i].s, t->opt.v[i].cfg, t->opt.v[i].lang);
    for (int i = 0; i < t->lopt.n; i++) it_push(lopt, t->lopt.v[i].s, t->lopt.v[i].cfg, t->lopt.v[i].lang);
    for (int i = 0; i < t->ldir.n; i++) it_push(ldir, t->ldir.v[i].s, t->ldir.v[i].cfg, t->ldir.v[i].lang);
    for (int i = 0; i < t->lib.n; i++) {
        tgt *l = find_tgt(r, t->lib.v[i].s);
        if (l) gather(r, l, seen, src, inc, def, opt, lopt, ldir, libs, libitems);
        else if (!sv_has(libs, t->lib.v[i].s)) { sv_push(libs, t->lib.v[i].s); it_push(libitems, t->lib.v[i].s, t->lib.v[i].cfg, LANG_ALL); }
    }
}

/* the folders a program's sources are in, and what in them isn't its */
static int src_walk(const char *path, const struct stat *st, void *ctx) { (void)st; if (is_source_file(path)) sv_push((strv *)ctx, path); return 0; }

static int out_dir(const char *rel) {               /* never sources: build output, hidden folders */
    if (starts_with(rel, "build/") || starts_with(rel, "dist/") || !strcmp(rel, "build") || !strcmp(rel, "dist")) return 1;
    for (const char *c = rel; *c; c++) if (*c == '.' && (c == rel || c[-1] == '/') && c[1] && c[1] != '/' && c[1] != '.') return 1;
    return 0;
}

static void sources_to_folders(prog *p, const char *root, const strv *mine) {
    strv inside = { 0 };
    int at_root = 0;
    for (int i = 0; i < mine->n; i++) {
        if (starts_with(mine->v[i], "../") || px_is_abs(mine->v[i])) { push_new(&p->source, mine->v[i]); continue; }
        sv_push(&inside, mine->v[i]);
        const char *slash = strchr(mine->v[i], '/');
        if (!slash) at_root = 1;
        else { char *top = xprintf("%.*s", (int)(slash - mine->v[i]), mine->v[i]); push_new(&p->folders, top); free(top); }
    }
    if (at_root) { sv_free(&p->folders); }                /* a file at the top: the whole folder, narrowed below */
    sv_sort(&p->folders);
    /* every source file in those folders that the program doesn't have */
    strv all = { 0 };
    if (!p->folders.n) {
        DIR *d = opendir(root);
        struct dirent *e;
        strv names = { 0 };
        while (d && (e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sv_push(&names, e->d_name);
        if (d) closedir(d);
        sv_sort(&names);
        for (int i = 0; i < names.n; i++) {
            if (out_dir(names.v[i])) continue;
            char *full = xprintf("%s/%s", root, names.v[i]);
            if (is_dir(full)) { strv sub = { 0 }; walk_files(full, src_walk, &sub); for (int k = 0; k < sub.n; k++) sv_push_own(&all, path_rel(root, sub.v[k])); sv_free(&sub); }
            else if (is_source_file(names.v[i])) sv_push(&all, names.v[i]);
            free(full);
        }
        sv_free(&names);
    } else {
        for (int i = 0; i < p->folders.n; i++) {
            char *full = xprintf("%s/%s", root, p->folders.v[i]);
            strv sub = { 0 };
            walk_files(full, src_walk, &sub);
            for (int k = 0; k < sub.n; k++) sv_push_own(&all, path_rel(root, sub.v[k]));
            sv_free(&sub); free(full);
        }
    }
    sv_sort(&all);
    strv unused = { 0 };
    for (int i = 0; i < all.n; i++) {
        if (out_dir(all.v[i]) || sv_has(&inside, all.v[i])) continue;
        int yours = 0;                                  /* beside or under the program's own sources (Core/Src) */
        for (int k = 0; k < p->app.n && !yours; k++) {
            size_t n = strlen(p->app.v[k]);
            yours = !strncmp(all.v[i], p->app.v[k], n) && all.v[i][n] == '/';
        }
        if (!yours) sv_push(&unused, all.v[i]);
    }
    /* a folder none of whose sources the program has: the folder, not each file */
    for (int i = 0; i < unused.n; i++) {
        char *best = NULL;
        char *d = xstrdup(unused.v[i]);
        for (char *slash = strrchr(d, '/'); slash; slash = strrchr(d, '/')) {
            *slash = 0;
            int used = 0;
            size_t n = strlen(d);
            for (int k = 0; k < inside.n && !used; k++) used = !strncmp(inside.v[k], d, n) && inside.v[k][n] == '/';
            if (used) break;
            free(best); best = xstrdup(d);
        }
        free(d);
        char *pat;
        if (best && !(p->folders.n && sv_has(&p->folders, best))) pat = strchr(best, '/') ? xprintf("%s/", best) : xprintf("/%s/", best);
        else pat = strchr(unused.v[i], '/') ? xstrdup(unused.v[i]) : xprintf("/%s", unused.v[i]);
        push_new(&p->exclude, pat);
        free(pat); free(best);
    }
    sv_free(&unused); sv_free(&all); sv_free(&inside);
}

static int make_prog(rd *r, tgt *t, const char *root, int compiler, prog *p, strv *notes) {
    memset(p, 0, sizeof *p);
    p->name = xstrdup(t->name);
    const vars *v = t->have_at ? &t->at : &r->v;
    const char *top = var_get(v, "CMAKE_SOURCE_DIR");
    items src = { 0 }, inc = { 0 }, def = { 0 }, opt = { 0 }, lopt = { 0 }, ldir = { 0 }, libitems = { 0 };
    strv seen = { 0 }, libs = { 0 };
    for (int i = 0; i < r->dir_inc.n; i++) it_push(&inc, r->dir_inc.v[i].s, r->dir_inc.v[i].cfg, 0);
    for (int i = 0; i < r->dir_def.n; i++) it_push(&def, r->dir_def.v[i].s, r->dir_def.v[i].cfg, 0);
    for (int i = 0; i < r->dir_opt.n; i++) it_push(&opt, r->dir_opt.v[i].s, r->dir_opt.v[i].cfg, r->dir_opt.v[i].lang);
    for (int i = 0; i < r->dir_ldir.n; i++) it_push(&ldir, r->dir_ldir.v[i].s, r->dir_ldir.v[i].cfg, 0);
    for (int i = 0; i < r->dir_lib.n; i++) { it_push(&libitems, r->dir_lib.v[i].s, r->dir_lib.v[i].cfg, 0); sv_push(&libs, r->dir_lib.v[i].s); }
    gather(r, t, &seen, &src, &inc, &def, &opt, &lopt, &ldir, &libs, &libitems);
    for (int i = 0; i < t->src.n; i++) {               /* CubeMX's MX_Application_Src and the top's "user sources" */
        char *rel = path_rel(root, t->src.v[i].s);
        char *slash = strrchr(rel, '/');
        if (slash) { *slash = 0; push_new(&p->app, rel); }
        free(rel);
    }

    /* the toolchain's flags */
    strv cf = { 0 }, cxf = { 0 }, lf = { 0 }, cfd = { 0 }, cfr = { 0 };
    flag_words(var_get(v, "CMAKE_C_FLAGS"), &cf);
    flag_words(var_get(v, "CMAKE_CXX_FLAGS"), &cxf);
    flag_words(var_get(v, "CMAKE_EXE_LINKER_FLAGS"), &lf);
    flag_words(var_get(v, "CMAKE_C_LINK_FLAGS"), &lf);
    flag_words(var_get(v, "CMAKE_C_FLAGS_DEBUG"), &cfd);
    flag_words(var_get(v, "CMAKE_C_FLAGS_RELEASE"), &cfr);
    int arm = cortex_m(&cf) || cortex_m(&lf);
    const char *cc = var_get(v, "CMAKE_C_COMPILER"), *cxx = var_get(v, "CMAKE_CXX_COMPILER");
    int clang = compiler == CUBEMX_CLANG && (arm || (cc && strstr(cc, "arm-none-eabi")));
    p->mcore = cortex_m(&cf) ? cortex_m(&cf) : cortex_m(&lf);
    if (clang) {
        p->cc = xstrdup("clang"); p->cxx = xstrdup("clang++");
        sv_push(&p->cflags, "--target=arm-none-eabi");
        sv_push(&p->ldflags, "--target=arm-none-eabi");
    } else {
        p->cc = xstrdup(cc && *cc ? cc : "cc");
        p->cxx = xstrdup(cxx && *cxx ? cxx : "c++");
    }
    for (int i = 0; i < cf.n; i++) add_flag(p, &p->cflags, cf.v[i], root, top, clang, 0, notes);
    for (int i = 0; i < cxf.n; i++) if (!sv_has(&cf, cxf.v[i])) add_flag(p, &p->cxxflags, cxf.v[i], root, top, clang, 0, notes);
    for (int i = 0; i < lf.n; i++) add_flag(p, &p->ldflags, lf.v[i], root, top, clang, 1, notes);
    for (int i = 0; i < cfd.n; i++) add_flag(p, &p->cfg_cflags[CFG_DEBUG], cfd.v[i], root, top, clang, 0, notes);
    for (int i = 0; i < cfr.n; i++) add_flag(p, &p->cfg_cflags[CFG_RELEASE], cfr.v[i], root, top, clang, 0, notes);
    /* C and C++ standards */
    const char *cs = var_get(v, "CMAKE_C_STANDARD"), *ce = var_get(v, "CMAKE_C_EXTENSIONS");
    const char *xs = var_get(v, "CMAKE_CXX_STANDARD"), *xe = var_get(v, "CMAKE_CXX_EXTENSIONS");
    if (cs && *cs) p->std_c = xprintf("%s%s", ce && is_false_const(ce) ? "c" : "gnu", cs);
    if (xs && *xs) p->std_cxx = xprintf("%s%s", xe && is_false_const(xe) ? "c++" : "gnu++", xs);
    /* the program's own: options (C++ only ones apart), defines, includes */
    for (int i = 0; i < opt.n; i++) {
        strv one = { 0 };
        flag_words(opt.v[i].s, &one);
        for (int k = 0; k < one.n; k++) {
            if (opt.v[i].cfg) add_flag(p, &p->cfg_cflags[opt.v[i].cfg], one.v[k], root, top, clang, 0, notes);
            else add_flag(p, opt.v[i].lang == LANG_CXX ? &p->cxxflags : &p->cflags, one.v[k], root, top, clang, 0, notes);
        }
        sv_free(&one);
    }
    for (int i = 0; i < lopt.n; i++) {
        strv one = { 0 };
        flag_words(lopt.v[i].s, &one);
        for (int k = 0; k < one.n; k++) add_flag(p, lopt.v[i].cfg ? &p->cfg_ldflags[lopt.v[i].cfg] : &p->ldflags, one.v[k], root, top, clang, 1, notes);
        sv_free(&one);
    }
    for (int i = 0; i < def.n; i++) {
        const char *d = starts_with(def.v[i].s, "-D") ? def.v[i].s + 2 : def.v[i].s;
        push_new(def.v[i].cfg ? &p->cfg_defines[def.v[i].cfg] : &p->defines, d);
    }
    for (int i = 0; i < inc.n; i++) { char *rel = path_rel(root, inc.v[i].s); push_new(&p->incdir, rel); free(rel); }
    for (int i = 0; i < ldir.n; i++) { char *rel = path_rel(root, ldir.v[i].s); char *j = xprintf("-L%s", rel); push_new(&p->ldflags, j); free(j); free(rel); }
    for (int i = 0; i < libitems.n; i++) {
        const char *l = libitems.v[i].s;
        strv *to = &p->cfg_libs[libitems.v[i].cfg];
        if (starts_with(l, "-l")) push_new(to, l + 2);
        else if (starts_with(l, "-")) add_flag(p, libitems.v[i].cfg ? &p->cfg_ldflags[libitems.v[i].cfg] : &p->ldflags, l, root, top, clang, 1, notes);
        else if (strchr(l, '/') || ends_with(l, ".a") || ends_with(l, ".o")) { char *a = path_join(top, l); char *rel = path_rel(root, a); push_new(libitems.v[i].cfg ? &p->cfg_ldflags[libitems.v[i].cfg] : &p->ldflags, rel); free(rel); free(a); }
        else push_new(to, l);
    }
    for (int i = 0; i < p->cfg_libs[CFG_ALL].n; i++) push_new(&p->libs, p->cfg_libs[CFG_ALL].v[i]);
    sv_free(&p->cfg_libs[CFG_ALL]);
    /* sources */
    strv mine = { 0 };
    for (int i = 0; i < src.n; i++) {
        if (src.v[i].cfg) { char *n = xprintf("%s is only in CMake's %s build: hxide builds it in both", src.v[i].s, src.v[i].cfg == CFG_DEBUG ? "Debug" : "Release"); push_new(notes, n); free(n); }
        if (!is_source_file(src.v[i].s)) continue;
        char *rel = path_rel(root, src.v[i].s);
        if (is_cxx_file(rel)) p->any_cxx = 1;
        if (access(src.v[i].s, F_OK)) { char *n = xprintf("%s: CMake names it, but it isn't there", rel); push_new(notes, n); free(n); }
        push_new(&mine, rel);
        free(rel);
    }
    sources_to_folders(p, root, &mine);
    /* names: the program's file, and its [target] after its core */
    const char *suffix = var_get(v, "CMAKE_EXECUTABLE_SUFFIX_C");
    if (!suffix) suffix = var_get(v, "CMAKE_EXECUTABLE_SUFFIX");
    p->out = xprintf("%s%s", t->name, suffix ? suffix : "");
    if (p->mcore) p->tname = (p->mcore - 1) % 10 ? xprintf("cm%dplus", (p->mcore - 1) / 10) : xprintf("cm%d", (p->mcore - 1) / 10);
    else {
        p->tname = xstrdup(t->name);
        for (char *c = p->tname; *c; c++) { *c = (char)tolower((unsigned char)*c); if (!isalnum((unsigned char)*c) && !strchr("_-.+", *c)) *c = '_'; }
    }
    if (!good_tname(p->out)) { free(p->out); p->out = xstrdup(p->tname); }
    sv_free(&mine); sv_free(&cf); sv_free(&cxf); sv_free(&lf); sv_free(&cfd); sv_free(&cfr);
    sv_free(&seen); sv_free(&libs);
    it_free(&src); it_free(&inc); it_free(&def); it_free(&opt); it_free(&lopt); it_free(&ldir); it_free(&libitems);
    return 0;
}

/* ---- the file ------------------------------------------------------------------------------------------ */

static void put_word(buf *b, const char *w) {
    int q = !*w || strpbrk(w, " \t\"'#\\");
    if (!q) { buf_adds(b, w); return; }
    buf_adds(b, "\"");
    for (const char *c = w; *c; c++) { if (*c == '"' || *c == '\\') buf_adds(b, "\\"); buf_add(b, c, 1); }
    buf_adds(b, "\"");
}

/* key = words, in lines of at most about 100 characters, each ending in the mark */
static void put_key(buf *b, const char *key, const strv *w, int one_per_line) {
    if (!w->n) return;
    buf line = { 0 };
    for (int i = 0; i <= w->n; i++) {
        buf word = { 0 };
        if (i < w->n) {
            char *s = xstrdup(w->v[i]);
            char *us = strchr(s, '\x1f');
            if (us) { *us = 0; put_word(&word, s); buf_adds(&word, " "); put_word(&word, us + 1); }
            else put_word(&word, s);
            free(s);
        }
        int flush = i == w->n || (line.n && (one_per_line || line.n + word.n > 90));
        if (flush && line.n) {
            buf_addf(b, "%-7s = %s", key, line.s);
            int pad = 60 - (int)(line.n + 10);
            buf_addf(b, "%*s%s\n", pad > 1 ? pad : 2, "", MARK);
            line.n = 0; line.s[0] = 0;
        }
        if (word.n) { if (line.n) buf_adds(&line, " "); buf_add(&line, word.s, word.n); }
        buf_free(&word);
    }
    buf_free(&line);
}
static void put_one(buf *b, const char *key, const char *v) {
    if (!v) return;
    strv w = { 0 };
    sv_push(&w, v);
    put_key(b, key, &w, 0);
    sv_free(&w);
}

/* what every program has, in the first one's order */
static void common(prog *ps, int n, size_t off, strv *out) {
    strv *first = (strv *)((char *)&ps[0] + off);
    for (int i = 0; i < first->n; i++) {
        int all = 1;
        for (int k = 1; k < n && all; k++) all = sv_has((strv *)((char *)&ps[k] + off), first->v[i]);
        if (all) push_new(out, first->v[i]);
    }
}
static void minus(const strv *from, const strv *take, strv *out) { for (int i = 0; i < from->n; i++) if (!sv_has(take, from->v[i])) sv_push(out, from->v[i]); }

static int same_str(prog *ps, int n, size_t off) {
    for (int k = 1; k < n; k++) {
        const char *a = *(char **)((char *)&ps[0] + off), *b = *(char **)((char *)&ps[k] + off);
        if ((a == NULL) != (b == NULL) || (a && strcmp(a, b))) return 0;
    }
    return 1;
}

static int by_core(const void *a, const void *b) {
    const prog *x = a, *y = b;
    if (x->mcore != y->mcore) return y->mcore - x->mcore;           /* the main (biggest) core first */
    return strcmp(x->tname, y->tname);
}

char *cubemx_generate(const char *dir_in, int compiler, char **name, strv *targets, strv *notes, char *err, size_t nerr) {
    char *root = px_realpath(dir_in, NULL);
    if (!root) { snprintf(err, nerr, "%s: no such folder", dir_in); return NULL; }
    for (char *c = root; *c; c++) if (*c == '\\') *c = '/';
    char *top_list = xprintf("%s/CMakeLists.txt", root);
    int has_top = !access(top_list, F_OK);
    free(top_list);
    /* the programs: the top level's executables, else each subfolder's (a dual-core project's CM7/ and CM4/) */
    rd tops[16];
    int ntops = 0, nprog = 0;
    if (has_top) {
        read_project(&tops[ntops++], root, root, notes);
        for (int i = 0; i < tops[0].nt; i++) nprog += tops[0].t[i].kind == K_EXE;
    }
    if (!nprog) {
        if (ntops) { rd_free(&tops[0]); ntops = 0; }
        DIR *d = opendir(root);
        strv subs = { 0 };
        struct dirent *e;
        while (d && (e = readdir(d))) if (e->d_name[0] != '.') sv_push(&subs, e->d_name);
        if (d) closedir(d);
        sv_sort(&subs);
        for (int i = 0; i < subs.n && ntops < 16; i++) {
            char *sub = xprintf("%s/%s", root, subs.v[i]);
            char *f = xprintf("%s/CMakeLists.txt", sub);
            if (!out_dir(subs.v[i]) && !access(f, F_OK)) {
                read_project(&tops[ntops], sub, root, notes);
                int any = 0;
                for (int k = 0; k < tops[ntops].nt; k++) any += tops[ntops].t[k].kind == K_EXE;
                if (any) { nprog += any; ntops++; } else rd_free(&tops[ntops]);
            }
            free(f); free(sub);
        }
        sv_free(&subs);
    }
    if (!nprog) {
        if (!has_top && !ntops) snprintf(err, nerr, "%s has no CMakeLists.txt, nor do its folders: generate the project in CubeMX with Project Manager > Toolchain/IDE: CMake", dir_in);
        else snprintf(err, nerr, "%s: no add_executable in its CMake files, so no program to build", dir_in);
        for (int i = 0; i < ntops; i++) rd_free(&tops[i]);
        free(root);
        return NULL;
    }
    prog *ps = xmalloc(sizeof *ps * (size_t)nprog);
    int np = 0;
    for (int i = 0; i < ntops; i++)
        for (int k = 0; k < tops[i].nt; k++)
            if (tops[i].t[k].kind == K_EXE) make_prog(&tops[i], &tops[i].t[k], root, compiler, &ps[np++], notes);
    qsort(ps, (size_t)np, sizeof *ps, by_core);
    for (int i = 1; i < np; i++)                      /* two of one core: the program's own name tells them apart */
        for (int k = 0; k < i; k++)
            if (!strcmp(ps[i].tname, ps[k].tname)) {
                char *t = xstrdup(ps[i].name);
                for (char *c = t; *c; c++) { *c = (char)tolower((unsigned char)*c); if (!isalnum((unsigned char)*c) && !strchr("_-.+", *c)) *c = '_'; }
                free(ps[i].tname); ps[i].tname = t;
            }
    /* the project's name: the top level's project(), else its folder's */
    const char *pn = has_top ? var_get(&tops[0].v, "CMAKE_PROJECT_NAME") : NULL;
    const char *base = strrchr(root, '/') ? strrchr(root, '/') + 1 : root;
    char *ioc = NULL;                                   /* else CubeMX's own project file's name: h745.ioc */
    DIR *d = opendir(root);
    struct dirent *e;
    while (d && (e = readdir(d))) if (ends_with(e->d_name, ".ioc") && strlen(e->d_name) > 4) { free(ioc); ioc = xprintf("%.*s", (int)strlen(e->d_name) - 4, e->d_name); }
    if (d) closedir(d);
    *name = xstrdup(pn && *pn && good_tname(pn) ? pn : ioc && good_tname(ioc) ? ioc : base);
    free(ioc);

    buf b = { 0 };
    /* the whole project: what every program shares */
    put_one(&b, "name", *name);
    if (same_str(ps, np, offsetof(prog, std_c))) put_one(&b, "std.c", ps[0].std_c);
    int any_cxx = 0;
    for (int i = 0; i < np; i++) any_cxx |= ps[i].any_cxx;
    if (any_cxx && same_str(ps, np, offsetof(prog, std_cxx))) put_one(&b, "std.cxx", ps[0].std_cxx);
    if (same_str(ps, np, offsetof(prog, cc))) put_one(&b, "cc", ps[0].cc);
    if (any_cxx && same_str(ps, np, offsetof(prog, cxx))) put_one(&b, "cxx", ps[0].cxx);
    static const struct { const char *key; size_t off; int lines; } keys[] = {
        { "cflags", offsetof(prog, cflags), 0 }, { "cxxflags", offsetof(prog, cxxflags), 0 },
        { "defines", offsetof(prog, defines), 0 }, { "incdir", offsetof(prog, incdir), 1 },
        { "ldflags", offsetof(prog, ldflags), 0 }, { "libs", offsetof(prog, libs), 0 },
    };
    strv shared[6];
    for (size_t k = 0; k < 6; k++) {
        memset(&shared[k], 0, sizeof shared[k]);
        if (!strcmp(keys[k].key, "cxxflags") && !any_cxx) continue;
        if (np > 1) common(ps, np, keys[k].off, &shared[k]);
        put_key(&b, keys[k].key, np > 1 ? &shared[k] : (strv *)((char *)&ps[0] + keys[k].off), keys[k].lines);
    }
    /* the configs: CMake's Debug and Release flags (the first program's: they're the toolchain's, the same for each) */
    for (int cfg = CFG_DEBUG; cfg <= CFG_RELEASE; cfg++) {
        buf s = { 0 };
        put_key(&s, "cflags", &ps[0].cfg_cflags[cfg], 0);
        put_key(&s, "defines", &ps[0].cfg_defines[cfg], 0);
        put_key(&s, "ldflags", &ps[0].cfg_ldflags[cfg], 0);
        put_key(&s, "libs", &ps[0].cfg_libs[cfg], 0);
        if (s.n) buf_addf(&b, "\n[%s]\n%s", cfg == CFG_DEBUG ? "debug" : "release", s.s);
        buf_free(&s);
        for (int i = 1; i < np; i++) {
            int differ = 0;
            for (int k = 0; k < ps[0].cfg_cflags[cfg].n || k < ps[i].cfg_cflags[cfg].n; k++)
                differ |= k >= ps[0].cfg_cflags[cfg].n || k >= ps[i].cfg_cflags[cfg].n || strcmp(ps[0].cfg_cflags[cfg].v[k], ps[i].cfg_cflags[cfg].v[k]);
            if (differ) { char *n = xprintf("%s's %s flags differ from %s's: hxide's [%s] has %s's", ps[i].name, cfg == CFG_DEBUG ? "Debug" : "Release", ps[0].name, cfg == CFG_DEBUG ? "debug" : "release", ps[0].name); push_new(notes, n); free(n); }
        }
    }
    /* each program: a [target] */
    for (int i = 0; i < np; i++) {
        prog *p = &ps[i];
        sv_push(targets, p->tname);
        buf_addf(&b, "\n[target %s]\n", p->tname);
        put_one(&b, "name", p->out);
        if (!same_str(ps, np, offsetof(prog, cc))) put_one(&b, "cc", p->cc);
        if (any_cxx && !same_str(ps, np, offsetof(prog, cxx))) put_one(&b, "cxx", p->cxx);
        if (!same_str(ps, np, offsetof(prog, std_c))) put_one(&b, "std.c", p->std_c);
        if (any_cxx && !same_str(ps, np, offsetof(prog, std_cxx))) put_one(&b, "std.cxx", p->std_cxx);
        if (np > 1) {
            for (size_t k = 0; k < 6; k++) {
                if (!strcmp(keys[k].key, "cxxflags") && !any_cxx) continue;
                strv own = { 0 };
                minus((strv *)((char *)p + keys[k].off), &shared[k], &own);
                put_key(&b, keys[k].key, &own, keys[k].lines);
                sv_free(&own);
            }
        }
        put_key(&b, "folder", &p->folders, 0);
        put_key(&b, "exclude", &p->exclude, 1);
        put_key(&b, "source", &p->source, 1);
    }
    for (size_t k = 0; k < 6; k++) sv_free(&shared[k]);
    for (int i = 0; i < np; i++) prog_free(&ps[i]);
    free(ps);
    for (int i = 0; i < ntops; i++) rd_free(&tops[i]);
    free(root);
    return b.s;
}

/* ---- importing again: replacing the marked lines --------------------------------------------------------- */

typedef struct { char *head; strv lines; } section;   /* head: "" for the top, else "[target cm7]" as written */

static int is_marked(const char *line) {
    size_t n = strlen(line);
    while (n && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '\r')) n--;
    return n >= strlen(MARK) && !strncmp(line + n - strlen(MARK), MARK, strlen(MARK));
}

/* "[target  cm7]  # x" -> "target cm7" */
static char *head_key(const char *line) {
    const char *s = line;
    while (*s == ' ' || *s == '\t') s++;
    if (*s != '[') return NULL;
    const char *e = strchr(s, ']');
    if (!e) return NULL;
    strv w = { 0 };
    char *in = xprintf("%.*s", (int)(e - s - 1), s + 1);
    split_words(in, &w);
    buf b = { 0 };
    for (int i = 0; i < w.n; i++) { if (i) buf_adds(&b, " "); buf_adds(&b, w.v[i]); }
    sv_free(&w); free(in);
    return b.s ? b.s : xstrdup("");
}

static int split_sections(const char *text, section **out) {
    int n = 1, cap = 8;
    section *s = xmalloc(sizeof *s * (size_t)cap);
    memset(s, 0, sizeof *s);
    s[0].head = xstrdup("");
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char *line = xprintf("%.*s", (int)len, p);
        char *k = head_key(line);
        if (k) {
            if (n == cap) { cap *= 2; s = xrealloc(s, sizeof *s * (size_t)cap); }
            memset(&s[n], 0, sizeof s[n]);
            s[n].head = k;
            sv_push(&s[n].lines, line);
            n++;
        } else sv_push(&s[n - 1].lines, line);
        free(line);
        p += len + (e ? 1 : 0);
    }
    *out = s;
    return n;
}

static void free_sections(section *s, int n) { for (int i = 0; i < n; i++) { free(s[i].head); sv_free(&s[i].lines); } free(s); }

char *cubemx_merge(const char *old_text, const char *gen) {
    section *o, *g;
    int no = split_sections(old_text, &o), ng = split_sections(gen, &g);
    int *used = xmalloc(sizeof *used * (size_t)(ng ? ng : 1));
    memset(used, 0, sizeof *used * (size_t)(ng ? ng : 1));
    buf b = { 0 };
    for (int i = 0; i < no; i++) {
        int gi = -1;
        for (int k = 0; k < ng; k++) if (!strcmp(g[k].head, o[i].head)) { gi = k; break; }
        int put = 0;
        /* its last unmarked line before the first marked one, or after the head: where the new ones go */
        for (int l = 0; l < o[i].lines.n; l++) {
            const char *line = o[i].lines.v[l];
            if (is_marked(line)) {
                if (!put && gi >= 0) {
                    for (int m = 0; m < g[gi].lines.n; m++) if (is_marked(g[gi].lines.v[m])) buf_addf(&b, "%s\n", g[gi].lines.v[m]);
                    put = 1;
                }
                continue;
            }
            buf_addf(&b, "%s\n", line);
            if (l == 0 && i > 0 && !put && gi >= 0) {   /* right after [section], if none of its lines were marked */
                int any = 0;
                for (int m = 1; m < o[i].lines.n; m++) any |= is_marked(o[i].lines.v[m]);
                if (!any) { for (int m = 0; m < g[gi].lines.n; m++) if (is_marked(g[gi].lines.v[m])) buf_addf(&b, "%s\n", g[gi].lines.v[m]); put = 1; }
            }
        }
        if (gi >= 0 && !put) {                         /* the top with no marked lines yet: they go at its end */
            while (b.n > 1 && b.s[b.n - 1] == '\n' && b.s[b.n - 2] == '\n') b.s[--b.n] = 0;
            for (int m = 0; m < g[gi].lines.n; m++) if (is_marked(g[gi].lines.v[m])) buf_addf(&b, "%s\n", g[gi].lines.v[m]);
        }
        if (gi >= 0) used[gi] = 1;
    }
    for (int k = 0; k < ng; k++) {                      /* sections the file didn't have */
        if (used[k]) continue;
        if (b.n && !(b.n > 1 && b.s[b.n - 1] == '\n' && b.s[b.n - 2] == '\n')) buf_adds(&b, "\n");
        for (int m = 0; m < g[k].lines.n; m++) if (g[k].lines.v[m][0]) buf_addf(&b, "%s\n", g[k].lines.v[m]);
    }
    while (b.n > 1 && b.s[b.n - 1] == '\n' && b.s[b.n - 2] == '\n') b.s[--b.n] = 0;
    free(used);
    free_sections(o, no); free_sections(g, ng);
    return b.s ? b.s : xstrdup("");
}

/* ---- the command ------------------------------------------------------------------------------------- */

static const char *HEADER =
    "# %s.hxproj -- imported from STM32CubeMX's CMake project by `hxide import cubemx`.\n"
    "# Lines ending in \"# cubemx\" are CubeMX's: importing again (after generating in CubeMX) rewrites\n"
    "# them. Settings of your own go on lines without it; keys add up, so a second \"defines =\" line\n"
    "# adds to the first. Sources are the folders' files: a new file in one builds with no import.\n";

int cubemx_import(const char *dir, int compiler, cubemx_result *r, char *err, size_t nerr) {
    memset(r, 0, sizeof *r);
    char *name = NULL;
    char *gen = cubemx_generate(dir, compiler, &name, &r->targets, &r->notes, err, nerr);
    if (!gen) return -1;
    char *root = px_realpath(dir, NULL);
    r->file = xprintf("%s/%s.hxproj", root, name);
    char *old = read_file(r->file, NULL);
    char *text;
    if (old) text = cubemx_merge(old, gen);
    else {
        char *h = xprintf(HEADER, name);
        text = xprintf("%s\n%s", h, gen);
        free(h);
        r->created = 1;
    }
    int rc = 0;
    if (!old || strcmp(old, text)) rc = write_file(r->file, text, strlen(text));
    if (rc) snprintf(err, nerr, "%s: can't write it", r->file);
    free(old); free(text); free(gen); free(root); free(name);
    return rc ? -1 : 0;
}

void cubemx_result_free(cubemx_result *r) { free(r->file); sv_free(&r->targets); sv_free(&r->notes); memset(r, 0, sizeof *r); }
