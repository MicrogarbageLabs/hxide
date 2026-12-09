/* cargo.c -- see cargo.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "cargo.h"
#include "json.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void rust_path_setup(void) {
    if (find_in_path("cargo")) return;
    const char *home = getenv("CARGO_HOME"), *h = getenv("HOME");
    char *bin = home && *home ? xprintf("%s/bin", home) : h ? xprintf("%s/.cargo/bin", h) : NULL;
    if (!bin) return;
    char *cargo = xprintf("%s/cargo", bin);
    if (!access(cargo, X_OK)) {
        const char *path = getenv("PATH");
        char *now = path && *path ? xprintf("%s:%s", path, bin) : xstrdup(bin);
        setenv("PATH", now, 1);
        free(now);
    }
    free(cargo);
    free(bin);
}

/* the first line a command prints; NULL if it failed */
static char *first_line(const char *cmd) {
    FILE *f = popen(cmd, "r");
    if (!f) return NULL;
    char line[PATH_MAX];
    char *got = fgets(line, sizeof line, f) ? xstrdup(line) : NULL;
    if (pclose(f) != 0) { free(got); return NULL; }
    if (got) got[strcspn(got, "\r\n")] = 0;
    if (got && !*got) { free(got); got = NULL; }
    return got;
}

char *rust_sysroot(void) {
    if (!find_in_path("rustc")) return NULL;
    return first_line("rustc --print sysroot 2>/dev/null");
}

char *rust_commit(void) {
    if (!find_in_path("rustc")) return NULL;
    FILE *f = popen("rustc -vV 2>/dev/null", "r");
    if (!f) return NULL;
    char line[512], *hash = NULL;
    while (fgets(line, sizeof line, f))
        if (!hash && starts_with(line, "commit-hash: ")) { hash = xstrdup(line + 13); hash[strcspn(hash, "\r\n ")] = 0; }
    pclose(f);
    if (hash && (!*hash || !strcmp(hash, "unknown"))) { free(hash); hash = NULL; }
    return hash;
}

/* ---- libtest's output ---------------------------------------------------------------- */

static void trim_end(char *s) { size_t n = strlen(s); while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0; }

/* a doctest's name says where it is: "src/lib.rs - double (line 3)" */
static void doctest_place(const char *name, char **file, int *line) {
    const char *dash = strstr(name, ".rs - ");
    const char *at = strrchr(name, '(');
    if (!dash || !at || strncmp(at, "(line ", 6)) return;
    free(*file);
    *file = xprintf("%.*s", (int)(dash + 3 - name), name);
    *line = atoi(at + 6);
}

static int find_case(const test_report *r, const char *name) {
    for (int i = r->n - 1; i >= 0; i--) if (!strcmp(r->v[i].name, name)) return i;
    return -1;
}

static void end_message(libtest *s, test_report *r) {
    if (s->section && s->msg.n && !*r->v[s->section - 1].message) {
        free(r->v[s->section - 1].message);
        r->v[s->section - 1].message = xstrdup(s->msg.s);
    }
    s->msg.n = 0;
    if (s->msg.s) s->msg.s[0] = 0;
    s->panic = 0;
}

static void add_msg(libtest *s, const char *text) {
    while (*text == ' ') text++;
    if (!*text) return;
    if (s->msg.n) buf_adds(&s->msg, "; ");
    buf_adds(&s->msg, text);
}

void libtest_line(libtest *s, const char *line, test_report *r) {
    const char *l = line;
    while (*l == ' ') l++;
    if (starts_with(l, "Running ")) {                   /* "Running unittests src/lib.rs (build/...)" */
        const char *src = l + 8;
        if (starts_with(src, "unittests ")) src += 10;
        const char *e = strstr(src, " (");
        free(s->target);
        s->target = e ? xprintf("%.*s", (int)(e - src), src) : xstrdup(src);
        return;
    }
    if (starts_with(l, "Doc-tests ")) { free(s->target); s->target = NULL; return; }
    if (starts_with(line, "running ") && strstr(line, " test")) { s->ran = 1; return; }

    size_t n = strlen(line);
    if (starts_with(line, "test ") && strstr(line, " ... ")) {          /* a result */
        const char *dots = strstr(line, " ... ");
        const char *res = dots + 5;
        const char *status = starts_with(res, "ok") ? "pass" : starts_with(res, "FAILED") ? "fail"
                           : starts_with(res, "ignored") ? "skip" : NULL;
        if (!status) return;
        test_case c = { 0 };
        c.name = xprintf("%.*s", (int)(dots - line - 5), line + 5);
        c.file = xstrdup(s->target ? s->target : "");
        c.status = xstrdup(status);
        c.message = xstrdup(starts_with(res, "ignored, ") ? res + 9 : "");
        doctest_place(c.name, &c.file, &c.line);
        test_add(r, &c);
        return;
    }
    if (starts_with(line, "---- ") && n > 17 && !strcmp(line + n - 12, " stdout ----")) {   /* a failure's output */
        end_message(s, r);
        char *name = xprintf("%.*s", (int)(n - 17), line + 5);
        s->section = find_case(r, name) + 1;
        free(name);
        return;
    }
    if (!s->section) return;
    if (!strcmp(line, "failures:") || starts_with(line, "test result:")) { end_message(s, r); s->section = 0; return; }
    test_case *c = &r->v[s->section - 1];
    const char *at = strstr(line, "panicked at ");
    if (starts_with(line, "thread '") && at) {          /* thread 'x' (123) panicked at src/a.rs:21:24: */
        end_message(s, r);
        char *where = xstrdup(at + 12);
        trim_end(where);
        size_t w = strlen(where);
        if (w && where[w - 1] == ':') where[--w] = 0;
        char *c2 = strrchr(where, ':');                  /* file:line:col */
        if (c2) *c2 = 0;
        char *c1 = strrchr(where, ':');
        if (c1 && c2) {
            *c1 = 0;
            if (!c->line || !*c->file || strcmp(c->file, where)) {   /* a doctest keeps its own place */
                free(c->file);
                c->file = xstrdup(where);
                c->line = atoi(c1 + 1);
            }
        }
        free(where);
        s->panic = 1;
        return;
    }
    if (starts_with(line, "note: ") || starts_with(line, "stack backtrace:")) { s->panic = 0; return; }
    if (s->panic || !*c->message) {                     /* the panic's message (or a doctest's first words) */
        if (!s->panic && s->msg.n) return;               /* outside a panic, only the first line */
        add_msg(s, line);
    }
}

void libtest_end(libtest *s, test_report *r) {
    end_message(s, r);
    s->section = 0;
    free(s->target);
    s->target = NULL;
    buf_free(&s->msg);
}

/* ---- running cargo -------------------------------------------------------------------- */

static void strip_ansi(char *s) {
    char *o = s;
    for (char *c = s; *c;) {
        if (*c == '\033' && c[1] == '[') { c += 2; while (*c && !isalpha((unsigned char)*c)) c++; if (*c) c++; continue; }
        *o++ = *c++;
    }
    *o = 0;
}

/* copy src over dst (a program cargo made, to dist/); only when it changed */
static int copy_out(const char *src, const char *dst, int *copied) {
    struct stat a, b;
    if (stat(src, &a)) return -1;
    if (!stat(dst, &b) && b.st_size == a.st_size && b.st_mtime >= a.st_mtime) return 0;
    size_t n;
    char *data = read_file(src, &n);
    if (!data) return -1;
    char *tmp = xprintf("%s.part", dst);
    int rc = write_file(tmp, data, n);
    free(data);
    if (!rc) rc = chmod(tmp, a.st_mode & 07777) | rename(tmp, dst);
    if (rc) remove(tmp);
    free(tmp);
    if (!rc) *copied = 1;
    return rc;
}

/* where rustc's paths start: cargo runs it in the workspace's folder */
static char *workspace_root(const project *p) {
    char *cmd = xprintf("cargo locate-project --workspace --message-format plain --manifest-path '%s' 2>/dev/null", p->manifest);
    char *m = first_line(cmd);
    free(cmd);
    if (!m) return NULL;
    char *slash = strrchr(m, '/');
    if (slash) *slash = 0;
    if (!strcmp(m, p->root)) { free(m); return NULL; }   /* the same: paths stay relative */
    return m;
}

/* a short diagnostic, with its path made absolute when it's from elsewhere in the workspace */
static void show_diag(const char *rendered, const char *wsroot) {
    char *t = xstrdup(rendered);
    trim_end(t);
    for (char *line = t, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (wsroot && *line && *line != '/' && *line != ' ' && strstr(line, ".rs:")) fprintf(stderr, "%s/%s\n", wsroot, line);
        else fprintf(stderr, "%s\n", line);
    }
    fflush(stderr);
    free(t);
}

int cargo_run(const project *p, const build_opts *o, const char *filter, build_result *r, test_report *t) {
    memset(r, 0, sizeof *r);
    memset(t, 0, sizeof *t);
    const char *cfg = o->config ? o->config : "debug";
    int release = !strcmp(cfg, "release");
    if (!release && strcmp(cfg, "debug")) { fprintf(stderr, "hxide: no config '%s' (debug or release)\n", cfg); return -1; }
    if (!find_in_path("cargo")) {
        fprintf(stderr, "hxide: can't find cargo (install Rust: https://rustup.rs)\n");
        return -1;
    }
    char *wsroot = workspace_root(p);

    strv a = { 0 };
    sv_push(&a, "cargo");
    sv_push(&a, o->tests ? "test" : "build");
    if (release) sv_push(&a, "--release");
    sv_push(&a, "--manifest-path"); sv_push(&a, p->manifest);
    sv_push(&a, "--message-format=json-diagnostic-short");
    if (o->tests) sv_push(&a, "--no-fail-fast");
    if (o->jobs > 0) sv_push_own(&a, xprintf("-j%d", o->jobs));
    if (o->verbose) sv_push(&a, "-v");
    if (o->tests && filter) { sv_push(&a, "--"); sv_push(&a, filter); }
    if (o->verbose) {
        for (int i = 0; i < a.n; i++) printf(i ? " %s" : "%s", a.v[i]);
        putchar('\n');
    }
    sv_push_own(&a, NULL);

    int fd[2];
    if (pipe(fd)) { perror("pipe"); a.n--; sv_free(&a); free(wsroot); return -1; }
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {                                   /* cargo's own messages and the tests' output, in order */
        dup2(fd[1], 1); dup2(fd[1], 2);
        close(fd[0]); close(fd[1]);
        char *target = xprintf("%s/build/cargo", p->root);
        setenv("CARGO_TARGET_DIR", target, 1);
        if (stderr_is_tty() || isatty(1)) setenv("CARGO_TERM_COLOR", "always", 0);
        execvp("cargo", a.v);
        fprintf(stderr, "hxide: can't run cargo: %s\n", strerror(errno));
        _exit(127);
    }
    close(fd[1]);
    a.n--;
    sv_free(&a);
    if (pid < 0) { close(fd[0]); free(wsroot); return -1; }

    strv made = { 0 }, shown = { 0 };
    libtest lt = { 0 };
    int ok_built = -1;                                /* build-finished's say */
    FILE *in = fdopen(fd[0], "r");
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    while ((len = getline(&line, &cap, in)) >= 0) {
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        if (line[0] == '{') {
            json *j = json_parse(line, (size_t)len);
            const char *why = json_str(json_get(j, "reason"), "");
            if (!strcmp(why, "compiler-message")) {
                const char *rendered = json_str(json_path(j, "message.rendered"), NULL);
                if (rendered && !sv_has(&shown, rendered)) {   /* a test build says it again */
                    show_diag(rendered, wsroot);
                    sv_push(&shown, rendered);
                }
            } else if (!strcmp(why, "compiler-artifact")) {
                if (json_num(json_get(j, "fresh"), 0)) r->up_to_date++; else r->compiled++;
                int test = json_num(json_path(j, "profile.test"), 0) != 0;
                const char *exe = json_str(json_get(j, "executable"), NULL);
                if (!test && exe) sv_push(&made, exe);
                const json *files = json_get(j, "filenames");
                for (int i = 0; !test && !exe && i < json_len(files); i++) {   /* a cdylib's .so, a staticlib's .a */
                    const char *f = json_str(json_at(files, i), "");
                    if (ends_with(f, ".so") || (ends_with(f, ".a") && !strstr(f, "/deps/"))) sv_push(&made, f);
                }
            } else if (!strcmp(why, "build-finished")) {
                ok_built = json_num(json_get(j, "success"), 0) != 0;
            } else if (!j) {
                puts(line);
            }
            json_free(j);
            continue;
        }
        puts(line);
        fflush(stdout);
        if (o->tests) { strip_ansi(line); libtest_line(&lt, line, t); }
    }
    free(line);
    fclose(in);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    libtest_end(&lt, t);
    free(wsroot);
    sv_free(&shown);

    int exited = WIFEXITED(st), code = exited ? WEXITSTATUS(st) : -1;
    int built = ok_built == 1 || (ok_built < 0 && exited && code == 0) || lt.ran;
    int rc = built ? 0 : -1;

    if (!rc) {                                        /* what it made, to dist/<config>/ */
        mkdirs(release ? "dist/release" : "dist/debug");
        const char *want = p->main ? p->main : p->name;
        for (int i = 0; i < made.n; i++) {
            const char *base = strrchr(made.v[i], '/');
            base = base ? base + 1 : made.v[i];
            char *dst = xprintf("dist/%s/%s", cfg, base);
            if (copy_out(made.v[i], dst, &r->linked)) { fprintf(stderr, "hxide: can't copy %s to %s\n", made.v[i], dst); rc = -1; }
            if (!r->output || !strcmp(base, want)) { free(r->output); r->output = dst; } else free(dst);
        }
    }
    sv_free(&made);
    if (rc || !o->tests) return rc;

    /* the failures, once more, in the form the output pane opens */
    for (int i = 0; i < t->n; i++) {
        const test_case *c = &t->v[i];
        if (strcmp(c->status, "fail")) continue;
        if (*c->file && c->line) printf("%s:%d: test %s failed: %s\n", c->file, c->line, c->name, c->message);
        else printf("test %s FAILED: %s\n", c->name, c->message);
    }
    printf("%d passed, %d failed, %d crashed, %d skipped\n", t->pass, t->fail, t->crash, t->skip);
    if (!exited) { fprintf(stderr, "hxide: cargo was killed by signal %d\n", WTERMSIG(st)); return 1; }
    return t->fail || t->crash || code ? 1 : 0;      /* a test binary that crashed fails without a result */
}

int cargo_clean(const project *p, const char *config) {
    int rc = 0;
    if (find_in_path("cargo")) {
        strv a = { 0 };
        sv_push(&a, "cargo"); sv_push(&a, "clean");
        sv_push(&a, "--manifest-path"); sv_push(&a, p->manifest);
        if (config) { sv_push(&a, "--profile"); sv_push(&a, !strcmp(config, "release") ? "release" : "dev"); }
        sv_push_own(&a, NULL);
        fflush(stdout); fflush(stderr);
        pid_t pid = fork();
        if (pid == 0) {
            char *target = xprintf("%s/build/cargo", p->root);
            setenv("CARGO_TARGET_DIR", target, 1);
            execvp("cargo", a.v);
            _exit(127);
        }
        int st = 0;
        if (pid < 0 || waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) rc = -1;
        a.n--;
        sv_free(&a);
    }
    if (config) {
        char *d = xprintf("dist/%s", config);
        rc |= remove_tree(d);
        free(d);
    } else {
        rc |= remove_tree("build") | remove_tree("dist");
    }
    return rc;
}
