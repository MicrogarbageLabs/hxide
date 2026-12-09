/* proj.c -- reading the project file, and finding its sources. */
#define _XOPEN_SOURCE 700
#include "proj.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- matching ------------------------------------------------------------------ */

// * and ? stay within a path segment; ** crosses them ("a/**/b" matches a/b and a/x/y/b)
int glob_match(const char *p, const char *s) {
    for (;;) {
        if (!*p) return !*s;
        if (p[0] == '*' && p[1] == '*') {
            p += 2;
            if (*p == '/') {                        /* "**" + "/": zero or more whole segments */
                p++;
                if (glob_match(p, s)) return 1;
                for (const char *t = s; *t; t++)
                    if (*t == '/' && glob_match(p, t + 1)) return 1;
                return 0;
            }
            if (!*p) return 1;
            for (const char *t = s;; t++) {
                if (glob_match(p, t)) return 1;
                if (!*t) return 0;
            }
        }
        if (*p == '*') {
            p++;
            for (const char *t = s;; t++) {
                if (glob_match(p, t)) return 1;
                if (!*t || *t == '/') return 0;
            }
        }
        if (!*s) return 0;
        if (*p == '?') { if (*s == '/') return 0; p++; s++; continue; }
        if (*p != *s) return 0;
        p++; s++;
    }
}

/* A pattern matches a path, or any directory it's in. With no slash it
   matches a name at any depth; a leading slash anchors it at the root; a
   trailing one matches directories only. */
int pattern_matches(const char *pat, const char *rel) {
    char *p = xstrdup(pat[0] == '/' ? pat + 1 : pat);
    size_t n = strlen(p);
    int dir_only = n && p[n - 1] == '/';
    if (dir_only) p[--n] = 0;
    int anchored = pat[0] == '/' || strchr(p, '/') != NULL;
    int hit = 0;
    char *cand = xstrdup(rel);
    for (int file = 1;; file = 0) {               /* the path itself, then each directory up */
        if (!(dir_only && file)) {
            const char *base = strrchr(cand, '/');
            hit = glob_match(p, anchored ? cand : base ? base + 1 : cand);
            if (hit) break;
        }
        char *slash = strrchr(cand, '/');
        if (!slash) break;
        *slash = 0;
    }
    free(cand);
    free(p);
    return hit;
}

int is_source_file(const char *rel) {
    static const char *const ext[] = { ".c", ".cc", ".cpp", ".cxx", ".c++", ".S", ".s", NULL };
    for (int i = 0; ext[i]; i++) if (ends_with(rel, ext[i])) return 1;
    return 0;
}

int is_cxx_file(const char *rel) {
    return ends_with(rel, ".cc") || ends_with(rel, ".cpp") || ends_with(rel, ".cxx") || ends_with(rel, ".c++");
}

static int under(const char *rel, const char *dir) {
    size_t n = strlen(dir);
    return !strncmp(rel, dir, n) && (!rel[n] || rel[n] == '/');
}

/* build output and hidden directories are never sources (nor cargo's target/) */
static int always_out(const char *rel) {
    if (under(rel, "build") || under(rel, "dist") || under(rel, "target")) return 1;
    for (const char *c = rel; *c; c++)
        if (*c == '.' && (c == rel || c[-1] == '/') && c[1] && c[1] != '/') return 1;
    return 0;
}

static int listed(const strv *pats, const char *rel) {
    int in = 0;
    for (int i = 0; i < pats->n; i++) {
        const char *pat = pats->v[i];
        int neg = pat[0] == '!';
        if (pattern_matches(neg ? pat + 1 : pat, rel)) in = !neg;
    }
    return in;
}

int proj_classify(const project *p, const char *rel) {
    if (p->cargo) {                                  /* cargo's layout says it all */
        if (!ends_with(rel, ".rs") || rel[0] == '.' || starts_with(rel, "../") || always_out(rel)) return FILE_OTHER;
        if (under(rel, "tests") || under(rel, "benches") || strstr(rel, "/tests/") || strstr(rel, "/benches/")) return FILE_TEST;
        return FILE_SOURCE;
    }
    if (!is_source_file(rel)) return FILE_OTHER;
    if (always_out(rel) || listed(&p->exclude, rel)) return FILE_EXCLUDED;
    return listed(&p->test, rel) ? FILE_TEST : FILE_SOURCE;
}

static void walk(const project *p, const char *rel, strv *src, strv *tst, strv *exc) {
    char *dir = *rel ? xprintf("%s/%s", p->root, rel) : xstrdup(p->root);
    DIR *d = opendir(dir);
    if (!d) { free(dir); return; }
    struct dirent *e;
    strv names = { 0 };
    while ((e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sv_push(&names, e->d_name);
    closedir(d);
    sv_sort(&names);
    for (int i = 0; i < names.n; i++) {
        char *r = *rel ? xprintf("%s/%s", rel, names.v[i]) : xstrdup(names.v[i]);
        char *full = xprintf("%s/%s", dir, names.v[i]);
        struct stat st;
        if (!lstat(full, &st)) {
            if (S_ISDIR(st.st_mode)) {
                if (!always_out(r)) walk(p, r, src, tst, exc);   /* links to directories aren't followed */
            } else if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
                int k = proj_classify(p, r);
                if (k == FILE_SOURCE && src) sv_push(src, r);
                else if (k == FILE_TEST && tst) sv_push(tst, r);
                else if (k == FILE_EXCLUDED && exc && !always_out(r)) sv_push(exc, r);
            }
        }
        free(full);
        free(r);
    }
    sv_free(&names);
    free(dir);
}

void proj_scan(const project *p, strv *src, strv *tst, strv *exc) { walk(p, "", src, tst, exc); }

/* ---- the file -------------------------------------------------------------------- */

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

/* a # or ; at the start of the line or after a space begins a comment */
static void strip_comment(char *s) {
    for (char *c = s; *c; c++)
        if ((*c == '#' || *c == ';') && (c == s || c[-1] == ' ' || c[-1] == '\t')) { *c = 0; return; }
}

static void set_str(char **dst, const char *v) { free(*dst); *dst = xstrdup(v); }

static char *find_project(const char *start, char *err, size_t nerr) {
    char *dir = realpath(start, NULL);
    if (!dir) { snprintf(err, nerr, "%s: no such file or directory", start); return NULL; }
    if (!is_dir(dir)) return dir;                    /* the file itself */
    for (;;) {
        DIR *d = opendir(dir);
        strv found = { 0 };
        struct dirent *e;
        while (d && (e = readdir(d))) if (ends_with(e->d_name, ".hxproj")) sv_push(&found, e->d_name);
        if (d) closedir(d);
        if (found.n == 1) {
            char *f = xprintf("%s/%s", strcmp(dir, "/") ? dir : "", found.v[0]);
            sv_free(&found); free(dir);
            return f;
        }
        if (!found.n) {                               /* a Rust project needs no .hxproj */
            char *cargo = xprintf("%s/Cargo.toml", strcmp(dir, "/") ? dir : "");
            if (!access(cargo, R_OK)) { free(dir); return cargo; }
            free(cargo);
        }
        if (found.n > 1) {
            snprintf(err, nerr, "%s has %d project files; pick one with -p", dir, found.n);
            sv_free(&found); free(dir);
            return NULL;
        }
        sv_free(&found);
        char *slash = strrchr(dir, '/');
        if (!slash || slash == dir) break;
        *slash = 0;
    }
    snprintf(err, nerr, "no .hxproj or Cargo.toml in %s or above it", start);
    free(dir);
    return NULL;
}

/* [package] name = "..." from a Cargo.toml; NULL if it has none (a workspace) */
static char *cargo_name(const char *manifest) {
    char *t = read_file(manifest, NULL);
    if (!t) return NULL;
    char *name = NULL;
    int in_package = 0;
    for (char *line = t, *next; line && !name; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *s = trim(line);
        if (*s == '[') { in_package = !strncmp(s, "[package]", 9); continue; }
        if (!in_package || strncmp(s, "name", 4)) continue;
        s = trim(s + 4);
        if (*s != '=') continue;
        s = trim(s + 1);
        if (*s != '"' && *s != '\'') continue;
        char *e = strchr(s + 1, *s);
        if (e) name = xprintf("%.*s", (int)(e - s - 1), s + 1);
    }
    free(t);
    return name;
}

/* what cargo makes: a program if there's src/main.rs or src/bin/ or a [[bin]] */
static int cargo_has_program(const char *root, const char *manifest) {
    char *m = xprintf("%s/src/main.rs", root), *b = xprintf("%s/src/bin", root);
    int yes = !access(m, R_OK) || is_dir(b);
    free(m); free(b);
    if (!yes) {
        char *t = read_file(manifest, NULL);
        yes = t && (strstr(t, "[[bin]]") || strstr(t, "[workspace]"));   /* a workspace's members may have them */
        free(t);
    }
    return yes;
}

static int load_cargo(project *p) {
    p->cargo = 1;
    p->manifest = xprintf("%s/Cargo.toml", p->root);
    char *n = cargo_name(p->manifest);
    if (n && !p->name) p->name = n; else free(n);
    if (!p->name) {                                  /* a workspace: the folder's name */
        const char *slash = strrchr(p->root, '/');
        p->name = xstrdup(slash && slash[1] ? slash + 1 : "app");
    }
    if (!p->kind) p->kind = xstrdup(cargo_has_program(p->root, p->manifest) ? "exe" : "lib");
    return 0;
}

int proj_load(const char *path, project *p, char *err, size_t nerr) {
    memset(p, 0, sizeof *p);
    if (!(p->file = find_project(path, err, nerr))) return -1;
    if (ends_with(p->file, "/Cargo.toml") || !strcmp(p->file, "Cargo.toml")) {
        p->root = xstrdup(p->file);
        char *slash = strrchr(p->root, '/');
        if (slash) *slash = 0;
        if (!*p->root) { free(p->root); p->root = xstrdup("/"); }
        load_cargo(p);
        goto defaults;
    }
    char *text = read_file(p->file, NULL);
    if (!text) { snprintf(err, nerr, "can't read %s", p->file); proj_free(p); return -1; }
    p->root = xstrdup(p->file);
    *strrchr(p->root, '/') = 0;
    if (!*p->root) set_str(&p->root, "/");

    flagset *sect = &p->base;
    int lineno = 0, bad = 0;
    for (char *line = text, *next; line && !bad; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        lineno++;
        strip_comment(line);
        char *s = trim(line);
        if (!*s) continue;
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (e) *e = 0;
            char *name = trim(s + 1);
            if (!e) bad = snprintf(err, nerr, "%s:%d: no ']'", p->file, lineno);
            else if (!strcmp(name, "debug")) sect = &p->debug;
            else if (!strcmp(name, "release")) sect = &p->release;
            else bad = snprintf(err, nerr, "%s:%d: unknown section [%s] (debug or release)", p->file, lineno, name);
            if (!bad) sect->given = 1;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) { bad = snprintf(err, nerr, "%s:%d: expected key = value", p->file, lineno); break; }
        *eq = 0;
        char *k = trim(s), *v = trim(eq + 1);
        if (!strcmp(k, "cflags")) split_words(v, &sect->cflags);
        else if (!strcmp(k, "cxxflags")) split_words(v, &sect->cxxflags);
        else if (!strcmp(k, "ldflags")) split_words(v, &sect->ldflags);
        else if (!strcmp(k, "libs")) split_words(v, &sect->libs);
        else if (sect != &p->base) bad = snprintf(err, nerr, "%s:%d: only cflags, cxxflags, ldflags and libs go in a section", p->file, lineno);
        else if (!strcmp(k, "name")) set_str(&p->name, v);
        else if (!strcmp(k, "kind")) {
            if (strcmp(v, "exe") && strcmp(v, "lib") && strcmp(v, "shared"))
                bad = snprintf(err, nerr, "%s:%d: kind is exe, lib or shared", p->file, lineno);
            else set_str(&p->kind, v);
        }
        else if (!strcmp(k, "main")) set_str(&p->main, v);
        else if (!strcmp(k, "std.c")) set_str(&p->std_c, v);
        else if (!strcmp(k, "std.cxx")) set_str(&p->std_cxx, v);
        else if (!strcmp(k, "cc")) set_str(&p->cc, v);
        else if (!strcmp(k, "cxx")) set_str(&p->cxx, v);
        else if (!strcmp(k, "ar")) set_str(&p->ar, v);
        else if (!strcmp(k, "incdir")) split_words(v, &p->incdirs);
        else if (!strcmp(k, "exclude")) split_words(v, &p->exclude);
        else if (!strcmp(k, "test")) { split_words(v, &p->test); p->test_given = 1; }
        else if (!strcmp(k, "source")) split_words(v, &p->extern_src);
        else if (!strcmp(k, "args")) split_words(v, &p->args);
        else if (!strcmp(k, "build")) {
            if (!strcmp(v, "cargo")) p->cargo = 1;
            else if (strcmp(v, "hxide")) bad = snprintf(err, nerr, "%s:%d: build is hxide or cargo", p->file, lineno);
        }
        else bad = snprintf(err, nerr, "%s:%d: unknown key '%s'", p->file, lineno, k);
    }
    free(text);
    if (bad) { proj_free(p); return -1; }

    if (p->cargo) {
        char *m = xprintf("%s/Cargo.toml", p->root);
        int there = !access(m, R_OK);
        free(m);
        if (!there) { snprintf(err, nerr, "%s: build = cargo, but there's no Cargo.toml beside it", p->file); proj_free(p); return -1; }
        load_cargo(p);
    }
    if (!p->name) {                                  /* the file's own name */
        const char *b = strrchr(p->file, '/') + 1;
        p->name = xprintf("%.*s", (int)(strlen(b) - strlen(".hxproj")), b);
    }
defaults:
    if (!p->kind) p->kind = xstrdup("exe");
    if (!p->std_c) p->std_c = xstrdup("c17");
    if (!p->std_cxx) p->std_cxx = xstrdup("c++20");
    if (!p->test_given) { sv_push(&p->test, "/tests/"); sv_push(&p->test, "/test/"); }
    if (!p->debug.given) split_words("-O0 -g3", &p->debug.cflags);
    if (!p->release.given) split_words("-O2 -DNDEBUG", &p->release.cflags);
    const char *e;
    if ((e = getenv("HXIDE_CC")) && *e) set_str(&p->cc, e); else if (!p->cc) p->cc = xstrdup("clang");
    if ((e = getenv("HXIDE_CXX")) && *e) set_str(&p->cxx, e); else if (!p->cxx) p->cxx = xstrdup("clang++");
    if ((e = getenv("HXIDE_AR")) && *e) set_str(&p->ar, e); else if (!p->ar) p->ar = xstrdup("ar");
    return 0;
}

static void flags_free(flagset *f) { sv_free(&f->cflags); sv_free(&f->cxxflags); sv_free(&f->ldflags); sv_free(&f->libs); }

void proj_free(project *p) {
    free(p->root); free(p->file); free(p->name); free(p->kind); free(p->main);
    free(p->std_c); free(p->std_cxx); free(p->cc); free(p->cxx); free(p->ar); free(p->manifest);
    flags_free(&p->base); flags_free(&p->debug); flags_free(&p->release);
    sv_free(&p->incdirs); sv_free(&p->exclude); sv_free(&p->test); sv_free(&p->extern_src); sv_free(&p->args);
    memset(p, 0, sizeof *p);
}

const flagset *proj_config(const project *p, const char *cfg) {
    if (!strcmp(cfg, "debug")) return &p->debug;
    if (!strcmp(cfg, "release")) return &p->release;
    return NULL;
}
