/* proj.c -- reading the project file, and finding its sources. */
#define _XOPEN_SOURCE 700
#include "proj.h"

#include <ctype.h>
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
    if (rel[0] == '/') return 0;                     /* a folder elsewhere: only hidden names inside it, below */
    while (starts_with(rel, "../")) rel += 3;        /* ../common/x.c: from common on */
    if (!strcmp(rel, "..")) return 0;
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

/* with folder = lines, only what's under one of them is in the project */
static int in_folders(const project *p, const char *rel) {
    if (!p->folders.n) return rel[0] != '/' && !starts_with(rel, "../");
    for (int i = 0; i < p->folders.n; i++) {
        const char *f = p->folders.v[i];
        if (!strcmp(f, ".") ? rel[0] != '/' && !starts_with(rel, "../") : under(rel, f)) return 1;
    }
    return 0;
}

int proj_in_folders(const project *p, const char *rel) { return in_folders(p, rel); }

int proj_classify(const project *p, const char *rel) {
    if (p->cargo) {                                  /* cargo's layout says it all */
        if (!ends_with(rel, ".rs") || rel[0] == '.' || starts_with(rel, "../") || always_out(rel)) return FILE_OTHER;
        if (under(rel, "tests") || under(rel, "benches") || strstr(rel, "/tests/") || strstr(rel, "/benches/")) return FILE_TEST;
        return FILE_SOURCE;
    }
    if (!is_source_file(rel) || !in_folders(p, rel)) return FILE_OTHER;
    if (always_out(rel) || listed(&p->exclude, rel)) return FILE_EXCLUDED;
    return listed(&p->test, rel) ? FILE_TEST : FILE_SOURCE;
}

/* a folder that's listed itself, inside another listed one: walked once, as its own */
static int nested_folder(const project *p, const char *rel) {
    for (int i = 0; i < p->folders.n; i++) if (!strcmp(p->folders.v[i], rel)) return 1;
    return 0;
}

static void walk(const project *p, const char *rel, strv *src, strv *tst, strv *exc) {
    char *dir = rel[0] == '/' ? xstrdup(rel) : *rel ? xprintf("%s/%s", p->root, rel) : xstrdup(p->root);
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
                if (!always_out(r) && !nested_folder(p, r)) walk(p, r, src, tst, exc);   /* links to directories aren't followed */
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

void proj_scan(const project *p, strv *src, strv *tst, strv *exc) {
    if (!p->folders.n) { walk(p, "", src, tst, exc); return; }
    for (int i = 0; i < p->folders.n; i++) walk(p, strcmp(p->folders.v[i], ".") ? p->folders.v[i] : "", src, tst, exc);
}

/* ---- the file -------------------------------------------------------------------- */

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

/* a # at the start of the line or after a space begins a comment. Not ;, which a
   value may hold (a shell command's "a ; b") */
static void strip_comment(char *s) {
    for (char *c = s; *c; c++)
        if (*c == '#' && (c == s || c[-1] == ' ' || c[-1] == '\t')) { *c = 0; return; }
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

static pconfig *config_add(project *p, const char *name) {
    p->configs = xrealloc(p->configs, sizeof *p->configs * (size_t)(p->nconfigs + 1));
    pconfig *c = &p->configs[p->nconfigs++];
    memset(c, 0, sizeof *c);
    c->name = xstrdup(name);
    return c;
}

static pconfig *config_find(const project *p, const char *name) {
    for (int i = 0; i < p->nconfigs; i++) if (!strcmp(p->configs[i].name, name)) return &p->configs[i];
    return NULL;
}

/* a config's or target's name: it's a folder's name too */
static int good_name(const char *s) {
    if (!*s || !strcmp(s, ".") || !strcmp(s, "..")) return 0;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("_-.+", *s))) return 0;
    return 1;
}

/* a folder = entry as kept: no trailing slash, no leading ./ */
static void add_folders(strv *out, const char *v) {
    strv w = { 0 };
    split_words(v, &w);
    for (int i = 0; i < w.n; i++) {
        char *f = w.v[i];
        while (starts_with(f, "./")) f += 2;
        size_t n = strlen(f);
        while (n > 1 && f[n - 1] == '/') f[--n] = 0;
        sv_push(out, *f ? f : ".");
    }
    sv_free(&w);
}

enum { S_BASE, S_CONFIG, S_TARGET, S_PACKAGE };

/* one key of a [package] section */
static int set_package_key(ppackage *k, const char *key, char *v, char *err, size_t nerr, const char *at) {
    if (!strcmp(key, "targets")) split_words(v, &k->targets);
    else if (!strcmp(key, "crlf")) split_words(v, &k->crlf);
    else if (!strcmp(key, "files")) {                /* a b -> c d: a as itself, b as c, d as itself */
        strv w = { 0 };
        split_words(v, &w);
        for (int i = 0; i < w.n; i++) {
            if (!strcmp(w.v[i], "->")) { sv_free(&w); return snprintf(err, nerr, "%s: '->' goes between a file and its new name", at); }
            const char *from = w.v[i], *to;
            if (i + 2 < w.n && !strcmp(w.v[i + 1], "->")) { to = w.v[i + 2]; i += 2; }
            else if (i + 1 < w.n && !strcmp(w.v[i + 1], "->")) { sv_free(&w); return snprintf(err, nerr, "%s: '->' goes between a file and its new name", at); }
            else { size_t n = strlen(from); while (n > 1 && from[n - 1] == '/') n--; const char *s = from + n; while (s > from && s[-1] != '/') s--; to = s; }
            char *t = xstrdup(to);
            size_t n = strlen(t);
            while (n > 1 && t[n - 1] == '/') t[--n] = 0;
            if (t[0] == '/' || !strcmp(t, "..") || starts_with(t, "../") || strstr(t, "/../") || !*t || !strcmp(t, ".")) {
                int r = snprintf(err, nerr, "%s: '%s' isn't a place in the package", at, to);
                free(t); sv_free(&w); return r;
            }
            sv_push(&k->files, from);
            sv_push_own(&k->files, t);
        }
        sv_free(&w);
    }
    else if (!strcmp(key, "archive")) {
        if (strcmp(v, "tar.gz") && strcmp(v, "zip") && strcmp(v, "none")) return snprintf(err, nerr, "%s: archive is tar.gz, zip or none", at);
        set_str(&k->archive, v);
    }
    else if (!strcmp(key, "folder")) {
        if (!*v || strchr(v, '/') || !strcmp(v, ".") || !strcmp(v, "..")) return snprintf(err, nerr, "%s: '%s' can't name a folder", at, v);
        set_str(&k->folder, v);
    }
    else if (!strcmp(key, "strip")) {
        if (strcmp(v, "yes") && strcmp(v, "no")) return snprintf(err, nerr, "%s: strip is yes or no", at);
        k->nostrip = !strcmp(v, "no");
    }
    else return snprintf(err, nerr, "%s: a package takes targets, files, folder, archive, crlf and strip, not '%s'", at, key);
    return 0;
}

/* one key = value line, into p (a target's: into p too, as it's the one loaded) */
static int set_key(project *p, flagset *sect, int where, const char *k, char *v, char *err, size_t nerr, const char *at) {
    if (!strcmp(k, "cflags")) split_words(v, &sect->cflags);
    else if (!strcmp(k, "cxxflags")) split_words(v, &sect->cxxflags);
    else if (!strcmp(k, "ldflags")) split_words(v, &sect->ldflags);
    else if (!strcmp(k, "libs")) split_words(v, &sect->libs);
    else if (!strcmp(k, "defines")) split_words(v, &sect->defines);
    else if (where == S_CONFIG) return snprintf(err, nerr, "%s: only cflags, cxxflags, ldflags, libs and defines go in a config", at);
    else if (!strcmp(k, "name") || !strcmp(k, "build")) {
        if (where == S_TARGET && !strcmp(k, "name")) {     /* a target's program has a name of its own */
            if (!good_name(v)) return snprintf(err, nerr, "%s: '%s' can't name a program (letters, digits, _ - . +)", at, v);
            set_str(&p->output, v);
            return 0;
        }
        if (where == S_TARGET) return snprintf(err, nerr, "%s: %s is the whole project's, not a target's", at, k);
        if (!strcmp(k, "name")) set_str(&p->name, v);
        else if (!strcmp(v, "cargo")) p->cargo = 1;
        else if (strcmp(v, "hxide")) return snprintf(err, nerr, "%s: build is hxide or cargo", at);
    }
    else if (!strcmp(k, "kind")) {
        if (strcmp(v, "exe") && strcmp(v, "lib") && strcmp(v, "shared")) return snprintf(err, nerr, "%s: kind is exe, lib or shared", at);
        set_str(&p->kind, v);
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
    else if (!strcmp(k, "env")) {
        strv w = { 0 };
        split_words(v, &w);
        for (int i = 0; i < w.n; i++) {
            const char *eq = strchr(w.v[i], '=');
            if (!eq || eq == w.v[i]) { int n = snprintf(err, nerr, "%s: env takes NAME=VALUE, not '%s'", at, w.v[i]); sv_free(&w); return n; }
            sv_push(&p->env, w.v[i]);
        }
        sv_free(&w);
    }
    else if (!strcmp(k, "folder")) add_folders(&p->folders, v);
    else return snprintf(err, nerr, "%s: unknown key '%s'", at, k);
    return 0;
}

int proj_load(const char *path, project *p, char *err, size_t nerr) { return proj_load_target(path, NULL, p, err, nerr); }

int proj_load_target(const char *path, const char *want, project *p, char *err, size_t nerr) {
    memset(p, 0, sizeof *p);
    config_add(p, "debug");
    config_add(p, "release");
    if (!(p->file = find_project(path, err, nerr))) { proj_free(p); return -1; }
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

    project other;                                   /* another target's keys go here: checked, then dropped */
    memset(&other, 0, sizeof other);
    project *into = p;
    flagset *sect = &p->base;
    int where = S_BASE, lineno = 0, bad = 0;
    for (char *line = text, *next; line && !bad; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        lineno++;
        strip_comment(line);
        char *s = trim(line);
        if (!*s) continue;
        char at[600];
        snprintf(at, sizeof at, "%s:%d", p->file, lineno);
        if (*s == '[') {
            char *e = strchr(s, ']');
            if (!e) { bad = snprintf(err, nerr, "%s: no ']'", at); break; }
            *e = 0;
            char *name = trim(s + 1);
            const char *word = NULL;
            if (!strncmp(name, "config", 6) && (name[6] == ' ' || name[6] == '\t')) word = "config";
            else if (!strncmp(name, "target", 6) && (name[6] == ' ' || name[6] == '\t')) word = "target";
            else if (!strncmp(name, "package", 7) && (name[7] == ' ' || name[7] == '\t')) word = "package";
            if (word) name = trim(name + strlen(word));
            if (!word && strcmp(name, "debug") && strcmp(name, "release")) {
                bad = snprintf(err, nerr, "%s: unknown section [%s] (debug, release, config NAME, target NAME or package NAME)", at, name);
                break;
            }
            if (!good_name(name)) { bad = snprintf(err, nerr, "%s: '%s' can't name a %s (letters, digits, _ - . +)", at, name, word ? word : "config"); break; }
            if (word && !strcmp(word, "package")) {
                for (int i = 0; i < p->npackages; i++)
                    if (!strcmp(p->packages[i].name, name)) { bad = snprintf(err, nerr, "%s: [package %s] again", at, name); break; }
                if (bad) break;
                p->packages = xrealloc(p->packages, sizeof *p->packages * (size_t)(p->npackages + 1));
                memset(&p->packages[p->npackages], 0, sizeof *p->packages);
                p->packages[p->npackages++].name = xstrdup(name);
                where = S_PACKAGE;
                continue;
            }
            if (word && !strcmp(word, "target")) {
                if (sv_has(&p->targets, name)) { bad = snprintf(err, nerr, "%s: [target %s] again", at, name); break; }
                sv_push(&p->targets, name);
                if (!p->target && (want ? !strcmp(want, name) : 1)) p->target = xstrdup(name);
                int mine = p->target && !strcmp(p->target, name);
                into = mine ? p : &other;
                sect = &into->base;
                where = S_TARGET;
                continue;
            }
            pconfig *c = config_find(p, name);
            if (!c) c = config_add(p, name);
            into = p;
            sect = &c->f;
            sect->given = 1;
            where = S_CONFIG;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) { bad = snprintf(err, nerr, "%s: expected key = value", at); break; }
        *eq = 0;
        bad = where == S_PACKAGE ? set_package_key(&p->packages[p->npackages - 1], trim(s), trim(eq + 1), err, nerr, at)
                                 : set_key(into, sect, where, trim(s), trim(eq + 1), err, nerr, at);
    }
    proj_free(&other);
    free(text);
    if (bad) { proj_free(p); return -1; }
    if (want && !p->target) {
        buf b = { 0 };
        for (int i = 0; i < p->targets.n; i++) buf_addf(&b, "%s%s", i ? ", " : "", p->targets.v[i]);
        snprintf(err, nerr, "%s: no target '%s'%s%s", p->file, want, p->targets.n ? " (it has " : " (it has none)", p->targets.n ? b.s : "");
        if (p->targets.n) snprintf(err + strlen(err), nerr - strlen(err), ")");
        buf_free(&b);
        proj_free(p);
        return -1;
    }
    if (p->cargo && p->targets.n) { snprintf(err, nerr, "%s: targets are for hxide's own builds, not cargo's", p->file); proj_free(p); return -1; }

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
    if (!p->output) p->output = xstrdup(p->name);
    if (!p->kind) p->kind = xstrdup("exe");
    if (!p->std_c) p->std_c = xstrdup("c17");
    if (!p->std_cxx) p->std_cxx = xstrdup("c++20");
    if (!p->test_given) { sv_push(&p->test, "/tests/"); sv_push(&p->test, "/test/"); }
    if (!p->configs[0].f.given) split_words("-O0 -g3", &p->configs[0].f.cflags);
    if (!p->configs[1].f.given) split_words("-O2 -DNDEBUG", &p->configs[1].f.cflags);
    const char *e;
    /* the file's own choice wins (a cross-compiling target needs its compiler); else the environment's */
    if (!p->cc) p->cc = xstrdup((e = getenv("HXIDE_CC")) && *e ? e : "clang");
    if (!p->cxx) p->cxx = xstrdup((e = getenv("HXIDE_CXX")) && *e ? e : "clang++");
    if (!p->ar) p->ar = xstrdup((e = getenv("HXIDE_AR")) && *e ? e : "ar");
    return 0;
}

static void flags_free(flagset *f) { sv_free(&f->cflags); sv_free(&f->cxxflags); sv_free(&f->ldflags); sv_free(&f->libs); sv_free(&f->defines); }

void proj_free(project *p) {
    for (int i = 0; i < p->npackages; i++) {
        ppackage *k = &p->packages[i];
        free(k->name); free(k->archive); free(k->folder);
        sv_free(&k->targets); sv_free(&k->files); sv_free(&k->crlf);
    }
    free(p->packages);
    free(p->root); free(p->file); free(p->name); free(p->output); free(p->kind); free(p->main);
    free(p->std_c); free(p->std_cxx); free(p->cc); free(p->cxx); free(p->ar); free(p->manifest);
    flags_free(&p->base);
    for (int i = 0; i < p->nconfigs; i++) { free(p->configs[i].name); flags_free(&p->configs[i].f); }
    free(p->configs);
    sv_free(&p->targets); free(p->target); sv_free(&p->folders);
    sv_free(&p->incdirs); sv_free(&p->exclude); sv_free(&p->test); sv_free(&p->extern_src); sv_free(&p->args);
    sv_free(&p->env);
    memset(p, 0, sizeof *p);
}

const flagset *proj_config(const project *p, const char *cfg) {
    pconfig *c = cfg ? config_find(p, cfg) : NULL;
    return c ? &c->f : NULL;
}

char *proj_outdir(const project *p, const char *cfg) { return p->target ? xprintf("%s/%s", p->target, cfg) : xstrdup(cfg); }

char *proj_template(const char *name) {
    return xprintf(
        "# %s.hxproj -- every C/C++ file under this directory is built, except what `exclude` names.\n"
        "name    = %s\n"
        "kind    = exe              # exe | lib | shared\n"
        "std.c   = c17\n"
        "std.cxx = c++20\n"
        "cflags  = -Wall -Wextra\n"
        "# folder  = src include    # only these are in the project (the default: all of the folder)\n"
        "# incdir  = include\n"
        "# libs    = m pthread\n"
        "# exclude = third_party/**\n"
        "# test    = tests/**       # (the default: tests/ and test/)\n"
        "\n"
        "[debug]\n"
        "cflags = -O0 -g3\n"
        "\n"
        "[release]\n"
        "cflags = -O2 -DNDEBUG\n", name, name);
}

/* saved holds "NAME=old value", or "NAME" for one that wasn't set */
void proj_env(const project *p, strv *saved) {
    for (int i = 0; i < p->env.n; i++) {
        const char *kv = p->env.v[i], *eq = strchr(kv, '=');
        char *name = xprintf("%.*s", (int)(eq - kv), kv);
        const char *old = getenv(name);
        sv_push_own(saved, old ? xprintf("%s=%s", name, old) : xstrdup(name));
        setenv(name, eq + 1, 1);
        free(name);
    }
}

void proj_env_restore(strv *saved) {
    for (int i = saved->n - 1; i >= 0; i--) {
        char *kv = saved->v[i], *eq = strchr(kv, '=');
        if (!eq) { unsetenv(kv); continue; }
        *eq = 0;
        setenv(kv, eq + 1, 1);
    }
    sv_free(saved);
}

/* the last --target=T or -target T in the flags, as clang takes it; NULL: none */
static const char *flags_triple(const strv *f, const char *was) {
    for (int i = 0; i < f->n; i++) {
        if (starts_with(f->v[i], "--target=")) was = f->v[i] + 9;
        else if (!strcmp(f->v[i], "-target") && i + 1 < f->n) was = f->v[++i];
    }
    return was;
}

/* what a cross compiler's name says it's for: arm-none-eabi of /opt/arm/bin/arm-none-eabi-gcc-14.exe. malloc'd;
   NULL for a plain one (gcc, clang-23) */
static char *cc_triple(const char *cc) {
    const char *base = cc;
    for (const char *c = cc; *c; c++) if (*c == '/' || *c == '\\') base = c + 1;
    char *s = xstrdup(base);
    size_t n = strlen(s);
    if (ends_with(s, ".exe")) s[n -= 4] = 0;
    while (n && (isdigit((unsigned char)s[n - 1]) || s[n - 1] == '.')) n--;       /* -14, -14.2 */
    if (n && s[n] && s[n - 1] == '-') s[n - 1] = 0;
    static const char *const tools[] = { "-gcc", "-g++", "-cc", "-c++", "-clang", "-clang++" };
    for (size_t i = 0; i < sizeof tools / sizeof *tools; i++) {
        if (!ends_with(s, tools[i]) || strlen(s) == strlen(tools[i])) continue;
        s[strlen(s) - strlen(tools[i])] = 0;
        return s;
    }
    free(s);
    return NULL;
}

static int windows_triple(const char *t) {
    return strstr(t, "windows") || strstr(t, "mingw") || strstr(t, "cygwin") || strstr(t, "msys");
}

int proj_makes_exe(const project *p, const char *cfg, int host_windows) {
    const flagset *f = proj_config(p, cfg);
    const char *t = flags_triple(&p->base.cflags, NULL);
    if (f) t = flags_triple(&f->cflags, t);
    t = flags_triple(&p->base.ldflags, t);            /* the link's own flags have the last word */
    if (f) t = flags_triple(&f->ldflags, t);
    if (t) return windows_triple(t) != 0;
    if (strstr(p->cc, "mingw")) return 1;
    char *c = cc_triple(p->cc);
    int exe = c ? windows_triple(c) != 0 : host_windows;
    free(c);
    return exe;
}

int proj_clean_dist(const project *p) {
    int rc = 0;
    for (int i = 0; i < p->nconfigs; i++) { char *d = xprintf("dist/%s", p->configs[i].name); rc |= remove_tree(d); free(d); }
    for (int i = 0; i < p->targets.n; i++) { char *d = xprintf("dist/%s", p->targets.v[i]); rc |= remove_tree(d); free(d); }
    rc |= remove_tree("dist/packages");
    rmdir("dist");                                   /* only if nothing else is in it */
    return rc;
}
