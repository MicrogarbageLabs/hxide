/* test.c -- see test.h. */
#define _XOPEN_SOURCE 700
#include "test.h"
#include "json.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include "plat.h"

/* ---- reading the runner's JSON lines (its own flat format, not JSON at large) --------- */

static const char *flat_str(const char *p, char **out) {
    buf b = { 0 };
    buf_add(&b, "", 0);
    if (*p != '"') { *out = b.s; return p; }
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
            if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                c = (char)strtol((char[]){ p[1], p[2], p[3], p[4], 0 }, NULL, 16);
                p += 4;
            }
            buf_add(&b, &c, 1);
            p++;
            continue;
        }
        buf_add(&b, p++, 1);
    }
    if (*p == '"') p++;
    *out = b.s;
    return p;
}

void test_add(test_report *r, const test_case *c) {
    if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 32; r->v = xrealloc(r->v, sizeof *r->v * (size_t)r->cap); }
    r->v[r->n++] = *c;
    if (!strcmp(c->status, "pass")) r->pass++;
    else if (!strcmp(c->status, "fail")) r->fail++;
    else if (!strcmp(c->status, "crash")) r->crash++;
    else if (!strcmp(c->status, "blocked")) r->blocked++;
    else r->skip++;
}

int read_results(const char *jsonl, test_report *r) {
    char *t = read_file(jsonl, NULL);
    if (!t) return -1;
    for (char *line = t, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        test_case c = { 0 };
        const char *p = line;
        while ((p = strchr(p, '"'))) {
            char *key;
            p = flat_str(p, &key);
            while (*p == ':' || *p == ' ') p++;
            if (*p == '"') {
                char *v;
                p = flat_str(p, &v);
                char **dst = !strcmp(key, "test") ? &c.name : !strcmp(key, "file") ? &c.file
                           : !strcmp(key, "status") ? &c.status : !strcmp(key, "message") ? &c.message : NULL;
                if (dst) { free(*dst); *dst = v; } else free(v);
            } else {
                char *end;
                double v = strtod(p, &end);
                if (!strcmp(key, "line")) c.line = (int)v;
                else if (!strcmp(key, "ms")) c.ms = v;
                p = end;
            }
            free(key);
        }
        if (!c.name || !c.status) { free(c.name); free(c.file); free(c.status); free(c.message); continue; }
        if (!c.file) c.file = xstrdup("");
        if (!c.message) c.message = xstrdup("");
        test_add(r, &c);
    }
    free(t);
    return 0;
}

/* ---- running a test program, under wine when it's a Windows one ------------------------------- */

static const char *runner;          /* what runs a .exe: wine, or NULL */

void tests_run_with(const char *wine) { runner = wine; }

static int under_wine(const char *path) { return runner && ends_with(path, ".exe"); }

/* start path with up to two arguments (NULL ends them early), under wine if it's a Windows
   program here; env as px_opts', plus WINEDEBUG=-all (wine's chatter) unless it's set */
static int start_test(px_proc *p, const char *path, const char *a1, const char *a2, px_opts *o) {
    const char *argv[5];
    int n = 0;
    if (under_wine(path)) argv[n++] = runner;
    argv[n++] = path; argv[n++] = a1; argv[n++] = a1 ? a2 : NULL; argv[n] = NULL;
    strv env = { 0 };
    for (int i = 0; o->env && o->env[i]; i++) sv_push(&env, o->env[i]);
    if (under_wine(path) && !getenv("WINEDEBUG")) sv_push(&env, "WINEDEBUG=-all");
    sv_push_own(&env, NULL);
    const char *const *was = o->env;
    o->env = (const char *const *)env.v;
    int rc = px_spawn(p, argv, o);
    int e = errno;
    o->env = was;
    env.n--;
    sv_free(&env);
    if (rc) fprintf(stderr, "hxide: can't run %s: %s\n", argv[0], strerror(e));
    return rc;
}

int run_tests(const char *bin, const char *config, const char *filter, test_report *r) {
    memset(r, 0, sizeof *r);
    char *out = xprintf("build/%s/test-results.jsonl", config);
    remove(out);
    char *path = xprintf("./%s", bin), *var = xprintf("HXTEST_OUT=%s", out);
    const char *env[] = { var, NULL };
    px_opts o = PX_OPTS;
    o.env = env;
    px_proc pr;
    int st = 0, bad = start_test(&pr, path, filter, NULL, &o) || px_wait(&pr, &st);
    free(path); free(var);
    if (bad) { free(out); return -1; }
    int rc = read_results(out, r);
    free(out);
    if (rc) { fprintf(stderr, "hxide: the test binary wrote no results\n"); return -1; }
    if (WIFSIGNALED(st)) {                        /* the runner itself died, not a test */
        fprintf(stderr, "hxide: the test runner was killed by signal %d\n", WTERMSIG(st));
        return -1;
    }
    return r->fail || r->crash ? 1 : 0;
}

/* ---- hxci's hxtests.h ----------------------------------------------------------------- */

/* a line that's  #include "hxtests.h"  or <hxtests.h>, or <hxci/hxtests.h> and the like */
static int includes_hxtests(const char *t) {
    for (const char *l = t; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
        const char *p = l;
        while (*p == ' ' || *p == '\t') p++;
        if (*p++ != '#') continue;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "include", 7)) continue;
        p += 7;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '"' && *p != '<') continue;
        const char *end = strpbrk(p + 1, "\">\n");
        if (!end || *end == '\n') continue;
        size_t n = (size_t)(end - p - 1);
        if (n >= 9 && !strncmp(end - 9, "hxtests.h", 9) && (n == 9 || end[-10] == '/')) return 1;
    }
    return 0;
}

int tests_use_hxci(const strv *files) {
    for (int i = 0; i < files->n; i++) {
        char *t = read_file(files->v[i], NULL);
        int yes = t && includes_hxtests(t);
        free(t);
        if (yes) return 1;
    }
    return 0;
}

int hxtests_has_main(const char *file) {
    char *t = read_file(file, NULL);
    int yes = 0;
    for (const char *l = t; l && *l && !yes; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
        while (*l == ' ' || *l == '\t') l++;
        yes = starts_with(l, "HXTESTS_MAIN(");
    }
    free(t);
    return yes;
}

static void set_str(char **dst, char *v) { free(*dst); *dst = v; }

void hxci_result(test_case *c, int wstatus, const char *events) {
    buf asserts = { 0 };
    int nasserts = 0, ended = 0;
    const char *end = "";
    char *first = NULL, *skip_why = NULL;
    for (const char *line = events; line && *line;) {
        const char *nl = strchr(line, '\n');
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        json *j = json_parse(line, n);
        const char *ev = json_str(json_get(j, "ev"), "");
        if (!strcmp(ev, "assert")) {
            const char *a = json_str(json_get(j, "a"), NULL), *b = json_str(json_get(j, "b"), NULL);
            const char *msg = json_str(json_get(j, "msg"), NULL);
            char *text = xprintf("%s failed: %s%s%s%s%s%s%s", json_str(json_get(j, "kind"), "check"),
                                 json_str(json_get(j, "expr"), ""), a ? " [" : "", a ? a : "", a ? " vs " : "",
                                 a && b ? b : "", a ? "]" : "", msg ? msg : "");
            if (!nasserts++) {
                first = text;
                set_str(&c->file, xstrdup(json_str(json_get(j, "file"), c->file ? c->file : "")));
                int l = (int)json_num(json_get(j, "line"), 0);
                if (l > 0) c->line = l;
            } else free(text);
        } else if (!strcmp(ev, "note")) {
            buf_addf(&asserts, "%snote: %s", asserts.n ? "; " : "", json_str(json_get(j, "msg"), ""));
        } else if (!strcmp(ev, "end")) {
            ended = 1;
            const char *st = json_str(json_get(j, "status"), "");
            end = !strcmp(st, "pass") ? "pass" : !strcmp(st, "skip") ? "skip" : "fail";
            if (*end == 's') { free(skip_why); skip_why = xstrdup(json_str(json_get(j, "reason"), "")); }
        }
        json_free(j);
        line = nl ? nl + 1 : NULL;
    }
    const char *status;
    char *msg;
    if (wstatus == -1) { status = "crash"; msg = xprintf("killed after %.0f ms, its timeout", c->ms); }
    else if (WIFSIGNALED(wstatus)) {
        status = "crash";
        msg = xprintf("killed by signal %d (%s)", WTERMSIG(wstatus), strsignal(WTERMSIG(wstatus)));
    } else if (WEXITSTATUS(wstatus) == 2) { status = "crash"; msg = xstrdup("hxtests error (see its output)"); }
    else if (WEXITSTATUS(wstatus) > 1 || !ended) {
        status = "crash";
        msg = WEXITSTATUS(wstatus) > 1 ? xprintf("exited with %d", WEXITSTATUS(wstatus))
                                       : xstrdup("ended without saying how (not an hxtests binary?)");
    } else if (WEXITSTATUS(wstatus) == 0 && !strcmp(end, "pass")) { status = "pass"; msg = xstrdup(""); }
    else if (!strcmp(end, "skip") && !nasserts) { status = "skip"; msg = xstrdup(skip_why ? skip_why : ""); }
    else {
        status = "fail";
        msg = nasserts > 1 ? xprintf("%s (and %d more)", first, nasserts - 1) : xstrdup(first ? first : "failed");
    }
    if (asserts.n && strcmp(status, "pass")) {
        char *m = xprintf("%s%s%s", msg, *msg ? "; " : "", asserts.s);
        free(msg);
        msg = m;
    }
    set_str(&c->status, xstrdup(status));
    set_str(&c->message, msg);
    free(skip_why);
    free(first);
    buf_free(&asserts);
}

/* the program's stdout, or NULL if it didn't exit 0 */
static char *capture(const char *path, const char *arg) {
    int fd[2];
    if (px_pipe(fd)) return NULL;
    px_opts o = PX_OPTS;
    o.in = PX_NULL;
    o.out = fd[1];
    px_proc pr;
    int bad = start_test(&pr, path, arg, NULL, &o);
    close(fd[1]);
    if (bad) { close(fd[0]); return NULL; }
    buf b = { 0 };
    char tmp[4096];
    ssize_t n;
    while ((n = read(fd[0], tmp, sizeof tmp)) > 0 || (n < 0 && errno == EINTR))
        if (n > 0) buf_add(&b, tmp, (size_t)n);
    close(fd[0]);
    int st = 0;
    if (px_wait(&pr, &st) || !WIFEXITED(st) || WEXITSTATUS(st)) { buf_free(&b); return NULL; }
    buf_add(&b, "", 0);
    return b.s;
}

typedef struct {
    char *id, *suite, *name, *file;
    int line, ndeps, *deps;          /* indexes; -1: in no binary built */
    const char *bin, *dir;           /* which binary has it, and its build/<dir>/ */
    const strv *env;                 /* NAME=VALUE for it (its target's env =), or NULL */
    char **dep_ids;
    long timeout_ms;
    int want, state;                 /* state: 0 not run, 1 passed, 2 failed, 3 blocked */
} hxt;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static void print_tail(const char *log) {
    char *t = read_file(log, NULL);
    if (!t || !t[strspn(t, " \t\r\n")]) { free(t); return; }   /* nothing, or only blank lines */
    int lines = 0;
    char *p = t + strlen(t);
    if (p > t && p[-1] == '\n') *--p = 0;
    while (p > t && lines < 20) if (*--p == '\n') lines++;
    if (*p == '\n') p++;
    printf("        output:\n");
    for (char *l = p, *nl; l; l = nl) {
        nl = strchr(l, '\n');
        if (nl) *nl++ = 0;
        printf("        | %s\n", l);
    }
    free(t);
}

static void run_one(hxt *T, int i, test_case *c) {
    hxt *t = &T[i];
    const char *bin = t->bin, *dir = t->dir;
    long extra_ms = under_wine(bin) ? 5000 : 0;      /* wine's start */
    char *base = xprintf("build/%s/hxci/%s/%s", dir, t->suite, t->name);
    char *out = xprintf("%s/out", base), *log = xprintf("%s/log.txt", base), *events = xprintf("%s/events.jsonl", base);
    remove_tree(base);
    mkdirs(out);
    char *path = xprintf("./%s", bin);
    strv env = { 0 };
    char *abs = realpath(out, NULL);
    sv_push_own(&env, xprintf("HXCI_TEST_DIR=%s", abs ? abs : out));
    free(abs);
    sv_push_own(&env, xprintf("HXCI_EVENTS=%s", events));
    sv_push(&env, "HXCI_ASSERT=log");
    for (int e = 0; t->env && e < t->env->n; e++) sv_push(&env, t->env->v[e]);   /* its target's env = */
    for (int d = 0; d < t->ndeps; d++) {
        if (t->deps[d] < 0) continue;
        const hxt *dt = &T[t->deps[d]];
        char *ddir = xprintf("build/%s/hxci/%s/%s/out", dir, dt->suite, dt->name);
        char *dabs = realpath(ddir, NULL);
        sv_push_own(&env, xprintf("HXCI_DEP_DIR_%s__%s=%s", dt->suite, dt->name, dabs ? dabs : ddir));
        free(dabs); free(ddir);
    }
    sv_push_own(&env, NULL);
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
    px_opts o = PX_OPTS;
    o.in = PX_NULL;
    if (fd >= 0) o.out = o.err = fd;
    o.env = (const char *const *)env.v;
    double t0 = now_ms();
    px_proc pr;
    int started = !start_test(&pr, path, "--hxci-run", t->id, &o);
    if (fd >= 0) close(fd);
    env.n--;
    sv_free(&env);
    int st = 0, timed_out = 0;
    if (started) {
        for (;;) {
            int w = px_try_wait(&pr, &st);
            if (w) break;
            if (now_ms() - t0 > (double)(t->timeout_ms + extra_ms)) {
                px_kill(&pr);
                px_wait(&pr, &st);
                timed_out = 1;
                t0 = now_ms() - (double)t->timeout_ms;   /* say the limit, not when the kill landed */
                break;
            }
            nanosleep(&(struct timespec){ 0, 250000 }, NULL);
        }
    }
    c->ms = now_ms() - t0;
    char *ev = read_file(events, NULL);
    hxci_result(c, !started ? (127 << 8) : timed_out ? -1 : st, ev);
    t->state = !strcmp(c->status, "pass") ? 1 : 2;
    const char *word = timed_out ? "TIMEOUT" : !strcmp(c->status, "pass") ? "PASS" : !strcmp(c->status, "fail") ? "FAIL" : !strcmp(c->status, "skip") ? "SKIP" : "CRASH";
    printf("%-7s %s (%.1f ms)%s%s\n", word, t->id, c->ms, strcmp(c->status, "fail") && *c->message ? ": " : "",
           strcmp(c->status, "fail") ? c->message : "");
    if (strcmp(c->status, "pass")) {                 /* each assert, where it failed, so the output pane opens it */
        for (const char *line = ev; line && *line;) {
            const char *nl = strchr(line, '\n');
            json *j = json_parse(line, nl ? (size_t)(nl - line) : strlen(line));
            const char *e = json_str(json_get(j, "ev"), "");
            if (!strcmp(e, "assert")) {
                const char *a = json_str(json_get(j, "a"), NULL), *b = json_str(json_get(j, "b"), NULL);
                const char *msg = json_str(json_get(j, "msg"), NULL);
                printf("        %s:%d: %s failed: %s", json_str(json_get(j, "file"), "?"), (int)json_num(json_get(j, "line"), 0),
                       json_str(json_get(j, "kind"), "check"), json_str(json_get(j, "expr"), ""));
                if (a) printf(" [%s vs %s]", a, b ? b : "");
                if (msg) printf(" %s", msg);
                printf("\n");
            } else if (!strcmp(e, "note")) printf("        note: %s\n", json_str(json_get(j, "msg"), ""));
            json_free(j);
            line = nl ? nl + 1 : NULL;
        }
        print_tail(log);
    }
    fflush(stdout);
    free(ev); free(path); free(base); free(out); free(log); free(events);
}

static void want(hxt *T, int i) {
    if (T[i].want) return;
    T[i].want = 1;
    for (int d = 0; d < T[i].ndeps; d++) if (T[i].deps[d] >= 0) want(T, T[i].deps[d]);
}

int run_hxtests(const hxbin *bins, int nbins, const char *filter, test_report *r) {
    memset(r, 0, sizeof *r);
    hxt *T = NULL;
    int n = 0;
    for (int b = 0; b < nbins; b++) {                  /* every binary's list, one after another */
        const char *bin = bins[b].path;
        char *path = xprintf("./%s", bin);
        char *list = capture(path, "--hxci-list");
        free(path);
        json *j = list ? json_parse(list, strlen(list)) : NULL;
        free(list);
        const json *tests = json_get(j, "tests");
        if (!tests) {
            fprintf(stderr, "hxide: %s didn't list its tests (--hxci-list)\n", bin);
            json_free(j);
            for (int i = 0; i < n; i++) {
                free(T[i].id); free(T[i].suite); free(T[i].name); free(T[i].file); free(T[i].deps);
                for (int d = 0; d < T[i].ndeps; d++) free(T[i].dep_ids[d]);
                free(T[i].dep_ids);
            }
            free(T);
            return -1;
        }
        const char *bin_suite = json_str(json_get(j, "suite"), "tests");
        int n0 = n, nb = json_len(tests);
        n += nb;
        T = xrealloc(T, sizeof *T * (size_t)(n ? n : 1));
        memset(T + n0, 0, sizeof *T * (size_t)nb);
        for (int i = n0; i < n; i++) {
            const json *t = json_at(tests, i - n0);
            T[i].bin = bin;
            T[i].dir = bins[b].dir;
            T[i].env = bins[b].env;
            T[i].suite = xstrdup(json_str(json_get(t, "suite"), bin_suite));
            T[i].name = xstrdup(json_str(json_get(t, "name"), "?"));
            T[i].id = xprintf("%s/%s", T[i].suite, T[i].name);
            T[i].file = xstrdup(json_str(json_get(t, "file"), ""));
            T[i].line = (int)json_num(json_get(t, "line"), 0);
            T[i].timeout_ms = (long)json_num(json_get(t, "timeout_ms"), 60000);
            const json *deps = json_get(t, "deps");
            T[i].ndeps = json_len(deps);
            T[i].deps = xmalloc(sizeof(int) * (size_t)(T[i].ndeps + 1));
            T[i].dep_ids = xmalloc(sizeof(char *) * (size_t)(T[i].ndeps + 1));
            for (int d = 0; d < T[i].ndeps; d++) {
                const char *id = json_str(json_at(deps, d), "");
                T[i].dep_ids[d] = strchr(id, '/') ? xstrdup(id) : xprintf("%s/%s", T[i].suite, id);
            }
        }
        json_free(j);
    }
    for (int i = 0; i < n; i++)
        for (int d = 0; d < T[i].ndeps; d++) {
            T[i].deps[d] = -1;
            for (int k = 0; k < n; k++) if (!strcmp(T[k].id, T[i].dep_ids[d])) T[i].deps[d] = k;
        }
    for (int i = 0; i < n; i++)
        if (!filter || strstr(T[i].id, filter)) want(T, i);

    /* in order: a test once all it needs has ended; source order otherwise (hxtests checked for cycles) */
    int left = 0;
    for (int i = 0; i < n; i++) left += T[i].want;
    while (left > 0) {
        int ran = 0;
        for (int i = 0; i < n; i++) {
            if (!T[i].want || T[i].state) continue;
            int ready = 1, bad = -1, other = -1;
            for (int d = 0; d < T[i].ndeps; d++) {
                int k = T[i].deps[d];
                if (k < 0) { other = d; continue; }
                if (!T[k].state) ready = 0;
                else if (T[k].state != 1 && bad < 0) bad = k;
            }
            if (!ready && bad < 0 && other < 0) continue;
            test_case c = { 0 };
            c.name = xstrdup(T[i].id);
            c.file = xstrdup(T[i].file);
            c.line = T[i].line;
            if (bad >= 0 || other >= 0) {              /* blocked: says by what */
                c.status = xstrdup("blocked");
                c.message = bad >= 0 ? xprintf("%s %s", T[bad].id, T[bad].state == 3 ? "was blocked" : "didn't pass")
                                     : xprintf("%s isn't in any test program built (another target's? test --all-targets runs them together)", T[i].dep_ids[other]);
                T[i].state = 3;
                printf("BLOCKED %s (%s)\n", T[i].id, c.message);
                fflush(stdout);
            } else {
                run_one(T, i, &c);
            }
            test_add(r, &c);
            left--;
            ran = 1;
        }
        if (!ran) break;                                /* a cycle: hxtests would have refused it */
    }
    printf("%d passed, %d failed, %d crashed, %d skipped, %d blocked\n", r->pass, r->fail, r->crash, r->skip, r->blocked);
    for (int i = 0; i < n; i++) {
        free(T[i].id); free(T[i].suite); free(T[i].name); free(T[i].file); free(T[i].deps);
        for (int d = 0; d < T[i].ndeps; d++) free(T[i].dep_ids[d]);
        free(T[i].dep_ids);
    }
    free(T);
    return r->fail || r->crash || r->blocked ? 1 : 0;
}

static void xml_esc(buf *b, const char *s) {
    for (; *s; s++) {
        if (*s == '<') buf_adds(b, "&lt;");
        else if (*s == '>') buf_adds(b, "&gt;");
        else if (*s == '&') buf_adds(b, "&amp;");
        else if (*s == '"') buf_adds(b, "&quot;");
        else if ((unsigned char)*s < 0x20 && *s != '\n' && *s != '\t') buf_addf(b, "&#%d;", *s);
        else buf_add(b, s, 1);
    }
}

int write_junit(const char *path, const char *suite, const test_report *r) {
    double total = 0;
    for (int i = 0; i < r->n; i++) total += r->v[i].ms;
    buf b = { 0 };
    buf_adds(&b, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuites>\n  <testsuite name=\"");
    xml_esc(&b, suite);
    buf_addf(&b, "\" tests=\"%d\" failures=\"%d\" errors=\"%d\" skipped=\"%d\" time=\"%.3f\">\n",
             r->n, r->fail, r->crash, r->skip + r->blocked, total / 1000);
    for (int i = 0; i < r->n; i++) {
        const test_case *c = &r->v[i];
        buf_adds(&b, "    <testcase name=\"");
        xml_esc(&b, c->name);
        buf_adds(&b, "\" classname=\"");
        xml_esc(&b, c->file);
        buf_addf(&b, "\" file=\"");
        xml_esc(&b, c->file);
        buf_addf(&b, "\" line=\"%d\" time=\"%.3f\"", c->line, c->ms / 1000);
        const char *tag = !strcmp(c->status, "fail") ? "failure" : !strcmp(c->status, "crash") ? "error"
                        : !strcmp(c->status, "skip") || !strcmp(c->status, "blocked") ? "skipped" : NULL;
        if (!tag) { buf_adds(&b, "/>\n"); continue; }
        buf_addf(&b, ">\n      <%s message=\"", tag);
        xml_esc(&b, c->message);
        buf_addf(&b, "\"/>\n    </testcase>\n");
    }
    buf_adds(&b, "  </testsuite>\n</testsuites>\n");
    int rc = write_file(path, b.s, b.n);
    buf_free(&b);
    return rc;
}

void test_report_free(test_report *r) {
    for (int i = 0; i < r->n; i++) { free(r->v[i].name); free(r->v[i].file); free(r->v[i].status); free(r->v[i].message); }
    free(r->v);
    memset(r, 0, sizeof *r);
}
