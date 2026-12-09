/* test.c -- see test.h. */
#define _XOPEN_SOURCE 700
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- reading the runner's JSON lines (its own flat format, not JSON at large) --------- */

static const char *json_str(const char *p, char **out) {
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

static void add_case(test_report *r, const test_case *c) {
    if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 32; r->v = xrealloc(r->v, sizeof *r->v * (size_t)r->cap); }
    r->v[r->n++] = *c;
    if (!strcmp(c->status, "pass")) r->pass++;
    else if (!strcmp(c->status, "fail")) r->fail++;
    else if (!strcmp(c->status, "crash")) r->crash++;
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
            p = json_str(p, &key);
            while (*p == ':' || *p == ' ') p++;
            if (*p == '"') {
                char *v;
                p = json_str(p, &v);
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
        add_case(r, &c);
    }
    free(t);
    return 0;
}

int run_tests(const char *bin, const char *config, const char *filter, test_report *r) {
    memset(r, 0, sizeof *r);
    char *out = xprintf("build/%s/test-results.jsonl", config);
    remove(out);
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {
        setenv("HXTEST_OUT", out, 1);
        char *path = xprintf("./%s", bin);
        if (filter) execl(path, path, filter, (char *)NULL);
        else execl(path, path, (char *)NULL);
        perror(path);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) < 0) { free(out); return -1; }
    int rc = read_results(out, r);
    free(out);
    if (rc) { fprintf(stderr, "hxide: the test binary wrote no results\n"); return -1; }
    if (WIFSIGNALED(st)) {                        /* the runner itself died, not a test */
        fprintf(stderr, "hxide: the test runner was killed by signal %d\n", WTERMSIG(st));
        return -1;
    }
    return r->fail || r->crash ? 1 : 0;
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
             r->n, r->fail, r->crash, r->skip, total / 1000);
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
                        : !strcmp(c->status, "skip") ? "skipped" : NULL;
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
