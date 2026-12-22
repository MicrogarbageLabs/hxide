/* build.c -- see build.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "build.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include "plat.h"

typedef struct {
    char *src, *obj, *dep, *cmdfile, *log;
    strv  argv;              /* the compile command */
    int   cxx, needed;
    px_proc    proc;              /* while it compiles */
} job;

typedef struct { job *v; int n, cap; } jobs_t;

static job *job_add(jobs_t *j) {
    if (j->n == j->cap) { j->cap = j->cap ? j->cap * 2 : 32; j->v = xrealloc(j->v, sizeof *j->v * (size_t)j->cap); }
    job *x = &j->v[j->n++];
    memset(x, 0, sizeof *x);
    return x;
}

static void jobs_free(jobs_t *j) {
    for (int i = 0; i < j->n; i++) {
        job *x = &j->v[i];
        free(x->src); free(x->obj); free(x->dep); free(x->cmdfile); free(x->log);
        sv_free(&x->argv);
    }
    free(j->v);
    memset(j, 0, sizeof *j);
}

/* ---- where hxtest.h is --------------------------------------------------------- */
const char *hxtest_include_dir(void) {
    static char found[PATH_MAX];
    if (*found) return found;
    const char *env = getenv("HXIDE_INCLUDE");
    if (env && *env) { snprintf(found, sizeof found, "%s", env); return found; }
    char exe[PATH_MAX];
    const char *self = px_self();
    if (self && strlen(self) < sizeof exe) {
        strcpy(exe, self);
        for (int up = 0; up < 4; up++) {           /* bin/../include, build/boot/../../include, ... */
            char *slash = strrchr(exe, '/');
            if (!slash) break;
            *slash = 0;
            char *h = xprintf("%s/include/hxtest.h", exe);
            int ok = access(h, R_OK) == 0;
            free(h);
            if (ok && strlen(exe) + 9 < sizeof found) { strcpy(found, exe); strcat(found, "/include"); return found; }
        }
    }
    if (access("/usr/local/include/hxtest.h", R_OK) == 0) return strcpy(found, "/usr/local/include");
    if (access("/usr/include/hxtest.h", R_OK) == 0) return strcpy(found, "/usr/include");
    return NULL;
}

/* ---- a toolchain beside hxide --------------------------------------------------------- */
/* A release folder holds hxide and toolchain/: clang, lld, lldb-dap and clangd, with a
   sysroot that clang's config file (toolchain/bin/clang.cfg) points at. Its bin/ goes first
   in PATH, so "clang", "ar" and "lldb-dap" are those; HXIDE_CC and cc = still win. */
const char *toolchain_path_setup(void) {
    static char bin[PATH_MAX];
    char exe[PATH_MAX];
    const char *self = px_self();
    if (!self || strlen(self) >= sizeof exe) return NULL;
    strcpy(exe, self);
    char *slash = strrchr(exe, '/');
    if (!slash) return NULL;
    *slash = 0;
    char *clang = xprintf("%s/toolchain/bin/clang", exe);
    int ok = px_exe_exists(clang);
    free(clang);
    if (!ok || strlen(exe) + 15 >= sizeof bin) return NULL;
    snprintf(bin, sizeof bin, "%s/toolchain/bin", exe);
    const char *path = getenv("PATH");
    char *now = path && *path ? xprintf("%s%c%s", bin, px_path_list_sep(), path) : xstrdup(bin);
    setenv("PATH", now, 1);
    free(now);
    return bin;
}

/* ---- deciding what to build -------------------------------------------------------- */

static char *joined(const strv *argv) {
    buf b = { 0 };
    for (int i = 0; i < argv->n; i++) { buf_adds(&b, argv->v[i]); buf_add(&b, "\n", 1); }
    if (!b.s) buf_add(&b, "", 0);
    return b.s;
}

/* the command differs from the one that made it last time */
static int command_changed(const char *cmdfile, const strv *argv) {
    char *now = joined(argv), *before = read_file(cmdfile, NULL);
    int changed = !before || strcmp(now, before);
    free(now); free(before);
    return changed;
}

/* the files a make-style .d file says the object depends on (its first rule only) */
static void read_deps(const char *dep, strv *out) {
    char *t = read_file(dep, NULL);
    if (!t) return;
    char *c = strchr(t, ':');
    while (c && c[1] && c[1] != ' ' && c[1] != '\n' && c[1] != '\\') c = strchr(c + 1, ':');   /* C:\ on odd systems */
    if (!c) { free(t); return; }
    c++;
    buf w = { 0 };
    for (;;) {
        if (*c == '\\' && c[1] == '\n') { c += 2; continue; }
        if (*c == '\\' && c[1] == '\r' && c[2] == '\n') { c += 3; continue; }
        if (*c == '\\' && c[1] == ' ') { buf_add(&w, " ", 1); c += 2; continue; }
        if (!*c || *c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') {
            if (w.n) { sv_push(out, w.s); w.n = 0; w.s[0] = 0; }
            if (!*c || *c == '\n') break;
            c++;
            continue;
        }
        buf_add(&w, c++, 1);
    }
    buf_free(&w);
    free(t);
}

static int needs_compile(const job *x) {
    int64_t t = mtime_ns(x->obj);
    if (t < 0 || command_changed(x->cmdfile, &x->argv)) return 1;
    strv deps = { 0 };
    read_deps(x->dep, &deps);
    int need = deps.n == 0;                           /* no record of what it read: build it */
    for (int i = 0; i < deps.n && !need; i++) {
        int64_t d = mtime_ns(deps.v[i]);
        need = d < 0 || d > t;
    }
    sv_free(&deps);
    return need;
}

/* MinGW names what it links NAME.exe whatever -o says, so say it too; a program for something else (a
   microcontroller's .elf) keeps its name, on Windows as well */
static const char *exe_ext(const project *p, const char *cfg) {
#ifdef _WIN32
    return proj_makes_exe(p, cfg, 1) ? ".exe" : "";
#else
    return proj_makes_exe(p, cfg, 0) ? ".exe" : "";
#endif
}

static void push_flags(strv *a, const project *p, const flagset *cfg, int cxx, int pic, int test) {
    sv_append(a, &p->base.cflags);
    sv_append(a, &cfg->cflags);
    for (int i = 0; i < p->base.defines.n; i++) sv_push_own(a, xprintf("-D%s", p->base.defines.v[i]));
    for (int i = 0; i < cfg->defines.n; i++) sv_push_own(a, xprintf("-D%s", cfg->defines.v[i]));
    if (cxx) { sv_append(a, &p->base.cxxflags); sv_append(a, &cfg->cxxflags); }
    for (int i = 0; i < p->incdirs.n; i++) sv_push_own(a, xprintf("-I%s", p->incdirs.v[i]));
    if (test && hxtest_include_dir()) sv_push_own(a, xprintf("-I%s", hxtest_include_dir()));
    if (pic) sv_push(a, "-fPIC");
}

/* where a source's object goes: its path under build/obj/<dir>/ (dir: the config, or target/config), and files from
   outside the root (source = ../x/y.c) under ext/, with each .. as "up" */
static char *obj_base(const char *dir, const char *src) {
    if (src[0] != '/' && !starts_with(src, "../")) return xprintf("build/obj/%s/%s", dir, src);
    buf b = { 0 };
    buf_addf(&b, "build/obj/%s/ext", dir);
    for (const char *c = src; *c;) {
        if (*c == '/') { c++; continue; }
        const char *e = strchr(c, '/');
        size_t n = e ? (size_t)(e - c) : strlen(c);
        if (n == 2 && c[0] == '.' && c[1] == '.') buf_adds(&b, "/up");
        else if (!(n == 1 && c[0] == '.')) { buf_add(&b, "/", 1); buf_add(&b, c, n); }
        c += n;
    }
    return b.s;
}

static int j_is_test(const job *x, const strv *tests) { return sv_has(tests, x->src); }

static void plan_compile(jobs_t *J, const project *p, const char *cfg, const char *dir, const char *src, int test) {
    job *x = job_add(J);
    x->src = xstrdup(src);
    char *base = obj_base(dir, src);
    x->obj = xprintf("%s.o", base);
    x->dep = xprintf("%s.d", base);
    x->cmdfile = xprintf("%s.cmd", base);
    x->log = xprintf("%s.log", base);
    free(base);
    x->cxx = is_cxx_file(src);
    int asm_ = ends_with(src, ".s") || ends_with(src, ".S");
    sv_push(&x->argv, x->cxx ? p->cxx : p->cc);
    if (!asm_) sv_push_own(&x->argv, xprintf("-std=%s", x->cxx ? p->std_cxx : p->std_c));
    push_flags(&x->argv, p, proj_config(p, cfg), x->cxx, !strcmp(p->kind, "shared"), test);
    sv_push(&x->argv, "-MMD"); sv_push(&x->argv, "-MP");
    sv_push(&x->argv, "-MF"); sv_push(&x->argv, x->dep);
    sv_push(&x->argv, "-c"); sv_push(&x->argv, x->src);
    sv_push(&x->argv, "-o"); sv_push(&x->argv, x->obj);
    x->needed = needs_compile(x);
}

/* ---- running them ---------------------------------------------------------------- */

/* argv, its output (both streams) to log; 0, or -1 having said why in the log */
static int spawn(px_proc *p, const strv *argv, const char *log) {
    if (mkdirs_for(log)) return -1;
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0666);
    const char **a = xmalloc(sizeof *a * (size_t)(argv->n + 1));
    for (int i = 0; i < argv->n; i++) a[i] = argv->v[i];
    a[argv->n] = NULL;
    px_opts o = PX_OPTS;
    o.in = PX_NULL;
    if (fd >= 0) o.out = o.err = fd;
    int rc = px_spawn(p, a, &o);
    if (rc && fd >= 0) {
        char *why = xprintf("hxide: can't run %s: %s\n", a[0], strerror(errno));
        if (write(fd, why, strlen(why)) < 0) { }
        free(why);
    }
    if (fd >= 0) close(fd);
    free(a);
    return rc;
}

static void show_log(const char *log) {
    size_t n;
    char *t = read_file(log, &n);
    if (t && n) { fwrite(t, 1, n, stderr); if (t[n - 1] != '\n') fputc('\n', stderr); }
    free(t);
}

static void print_cmd(const strv *argv) {
    for (int i = 0; i < argv->n; i++) printf(i ? " %s" : "%s", argv->v[i]);
    putchar('\n');
}

/* the color flag isn't part of the stored command, so a terminal and CI share objects */
static void with_color(strv *run, const strv *argv, const project *p) {
    sv_append(run, argv);
    if (stderr_is_tty() && (strstr(p->cc, "clang") || strstr(p->cc, "gcc"))) sv_push(run, "-fdiagnostics-color=always");
}

static int run_compiles(jobs_t *J, const project *p, const build_opts *o, build_result *r) {
    int max = o->jobs > 0 ? o->jobs : px_ncpu();
    if (max < 1) max = 1;
    int total = 0, done = 0, running = 0, next = 0, stop = 0;
    for (int i = 0; i < J->n; i++) {
        if (J->v[i].needed) { total++; continue; }
        r->up_to_date++;
        show_log(J->v[i].log);                        /* its warnings still stand until they're fixed */
    }
    while (done < total) {
        while (!stop && running < max && next < J->n) {
            job *x = &J->v[next++];
            if (!x->needed) continue;
            strv run = { 0 };
            with_color(&run, &x->argv, p);
            mkdirs_for(x->obj);
            remove(x->cmdfile);                       /* a failed or stopped compile must run again */
            if (o->verbose) print_cmd(&run);
            int bad = spawn(&x->proc, &run, x->log);
            sv_free(&run);
            if (bad) { x->proc.id = 0; r->failed++; stop = 1; done++; show_log(x->log); continue; }
            running++;
        }
        if (!running) break;
        int st;
        px_proc *ps = xmalloc(sizeof *ps * (size_t)J->n);
        for (int i = 0; i < J->n; i++) ps[i] = J->v[i].proc;
        int which = px_wait_any(ps, J->n, &st);
        free(ps);
        if (which < 0) break;
        for (int i = which; i == which; i++) {
            job *x = &J->v[i];
            x->proc.id = x->proc.job = 0;
            running--; done++;
            int ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
            printf("[%d/%d] %s %s\n", done, total, ok ? (x->cxx ? "c++" : "cc ") : "FAILED", x->src);
            fflush(stdout);
            show_log(x->log);
            if (ok) {
                char *c = joined(&x->argv);
                write_file(x->cmdfile, c, strlen(c));
                free(c);
                r->compiled++;
            } else {
                r->failed++;
                stop = 1;                             /* let the running ones finish, start no more */
            }
        }
    }
    return r->failed ? -1 : 0;
}

/* ---- linking ---------------------------------------------------------------------- */

static int link_one(const project *p, const char *cfg, const char *dir, const build_opts *o, const strv *objs,
                    const char *out, int kind_lib, int kind_shared, int any_cxx, int *linked) {
    strv a = { 0 };
    const flagset *f = proj_config(p, cfg);
    if (kind_lib) {
        sv_push(&a, p->ar); sv_push(&a, "rcs"); sv_push(&a, out);
        sv_append(&a, objs);
    } else {
        sv_push(&a, any_cxx ? p->cxx : p->cc);
        if (kind_shared) sv_push(&a, "-shared");
        sv_append(&a, objs);
        sv_push(&a, "-o"); sv_push(&a, out);
        sv_append(&a, &p->base.ldflags);
        sv_append(&a, &f->ldflags);
        for (int i = 0; i < p->base.libs.n; i++) sv_push_own(&a, xprintf("-l%s", p->base.libs.v[i]));
        for (int i = 0; i < f->libs.n; i++) sv_push_own(&a, xprintf("-l%s", f->libs.v[i]));
    }
    char *base = strrchr(out, '/');
    char *cmdfile = xprintf("build/obj/%s/link-%s.cmd", dir, base ? base + 1 : out);
    char *log = xprintf("build/obj/%s/link-%s.log", dir, base ? base + 1 : out);
    int64_t t = mtime_ns(out);
    int need = t < 0 || command_changed(cmdfile, &a);
    for (int i = 0; i < objs->n && !need; i++) need = mtime_ns(objs->v[i]) > t;
    int rc = 0;
    if (need) {
        mkdirs_for(out);
        remove(cmdfile);
        if (kind_lib) remove(out);                    /* ar adds to what's there */
        if (o->verbose) print_cmd(&a);
        px_proc pr;
        int st = 0;
        if (spawn(&pr, &a, log) || px_wait(&pr, &st) || !WIFEXITED(st) || WEXITSTATUS(st)) rc = -1;
        printf("%s %s\n", rc ? "FAILED" : kind_lib ? "ar " : "ld ", out);
        fflush(stdout);
        show_log(log);
        if (!rc) { char *c = joined(&a); write_file(cmdfile, c, strlen(c)); free(c); *linked = 1; }
    }
    free(cmdfile); free(log);
    sv_free(&a);
    return rc;
}

/* ---- main() ------------------------------------------------------------------------- */

/* the source with main() in it, for leaving it out of the test binary */
static char *find_main(const strv *srcs, char *err, size_t nerr) {
    char *found = NULL;
    for (int i = 0; i < srcs->n; i++) {
        char *t = read_file(srcs->v[i], NULL);
        if (!t) continue;
        int has = 0;
        for (char *c = strstr(t, "main"); c && !has; c = strstr(c + 4, "main")) {
            if (c > t && (c[-1] == '_' || (c[-1] >= 'a' && c[-1] <= 'z') || (c[-1] >= 'A' && c[-1] <= 'Z') || (c[-1] >= '0' && c[-1] <= '9'))) continue;
            const char *b = c;                       /* "int" before it, at the start of a line */
            while (b > t && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\n')) b--;
            if (b - t < 3 || strncmp(b - 3, "int", 3) || (b - 3 > t && b[-4] != '\n')) continue;
            const char *a = c + 4;
            while (*a == ' ' || *a == '\t') a++;
            has = *a == '(';
        }
        free(t);
        if (!has) continue;
        if (found) {
            snprintf(err, nerr, "main() is in both %s and %s: say which in the project file (main = ...)", found, srcs->v[i]);
            free(found);
            return NULL;
        }
        found = xstrdup(srcs->v[i]);
    }
    return found;
}

static void write_compile_commands(const project *p, const jobs_t *J) {
    buf b = { 0 };
    buf_adds(&b, "[\n");
    for (int i = 0; i < J->n; i++) {
        buf_addf(&b, "  { \"directory\": \"%s\", \"file\": \"%s\", \"arguments\": [", p->root, J->v[i].src);
        for (int k = 0; k < J->v[i].argv.n; k++) {
            buf_adds(&b, k ? ", \"" : "\"");
            for (const char *c = J->v[i].argv.v[k]; *c; c++) {
                if (*c == '"' || *c == '\\') buf_add(&b, "\\", 1);
                buf_add(&b, c, 1);
            }
            buf_add(&b, "\"", 1);
        }
        buf_adds(&b, i + 1 < J->n ? "] },\n" : "] }\n");
    }
    buf_adds(&b, "]\n");
    write_file("build/compile_commands.json", b.s, b.n);
    buf_free(&b);
}

static const char *HXTEST_MAIN_C = "/* made by hxide: the test runner */\n#define HXTEST_MAIN\n#include \"hxtest.h\"\n";

int build(const project *p, const build_opts *o, build_result *r) {
    memset(r, 0, sizeof *r);
    const char *cfg = o->config ? o->config : "debug";
    if (!proj_config(p, cfg)) {
        fprintf(stderr, "hxide: no config '%s' (", cfg);
        for (int i = 0; i < p->nconfigs; i++) fprintf(stderr, "%s%s", i ? ", " : "", p->configs[i].name);
        fprintf(stderr, ")\n");
        return -1;
    }
    if (!find_in_path(p->cc)) {
        fprintf(stderr, "hxide: can't find the C compiler '%s' (install it, or set HXIDE_CC or cc = in the project)\n", p->cc);
        return -1;
    }
    strv srcs = { 0 }, tests = { 0 };
    proj_scan(p, &srcs, o->tests ? &tests : NULL, NULL);
    for (int i = 0; i < p->extern_src.n; i++) {
        if (mtime_ns(p->extern_src.v[i]) < 0) {
            fprintf(stderr, "hxide: %s (source = in the project) isn't there\n", p->extern_src.v[i]);
            sv_free(&srcs); sv_free(&tests);
            return -1;
        }
        sv_push(&srcs, p->extern_src.v[i]);
    }
    int any_cxx = 0;
    for (int i = 0; i < srcs.n; i++) any_cxx |= is_cxx_file(srcs.v[i]);
    if (any_cxx && !find_in_path(p->cxx)) {
        fprintf(stderr, "hxide: can't find the C++ compiler '%s' (install it, or set HXIDE_CXX or cxx = in the project)\n", p->cxx);
        sv_free(&srcs); sv_free(&tests);
        return -1;
    }

    char *dir = proj_outdir(p, cfg);
    jobs_t J = { 0 };
    for (int i = 0; i < srcs.n; i++) plan_compile(&J, p, cfg, dir, srcs.v[i], 0);
    int nmain = J.n;
    char *runner = NULL;
    int hxci = o->tests && tests_use_hxci(&tests);         /* hxci's hxtests.h: the tests bring their own main */
    if (o->tests && tests.n && hxci) {
        for (int i = 0; i < tests.n; i++) plan_compile(&J, p, cfg, dir, tests.v[i], 1);
    } else if (o->tests && tests.n) {
        if (!hxtest_include_dir()) {
            fprintf(stderr, "hxide: can't find hxtest.h (set HXIDE_INCLUDE to its directory)\n");
            jobs_free(&J); sv_free(&srcs); sv_free(&tests); free(dir);
            return -1;
        }
        runner = xprintf("build/obj/%s/hxtest_main.c", dir);
        char *have = read_file(runner, NULL);
        if (!have || strcmp(have, HXTEST_MAIN_C)) write_file(runner, HXTEST_MAIN_C, strlen(HXTEST_MAIN_C));
        free(have);
        for (int i = 0; i < tests.n; i++) plan_compile(&J, p, cfg, dir, tests.v[i], 1);
        plan_compile(&J, p, cfg, dir, runner, 1);
    }

    int rc = run_compiles(&J, p, o, r);
    if (!rc) write_compile_commands(p, &J);

    int is_lib = !strcmp(p->kind, "lib"), is_shared = !strcmp(p->kind, "shared");
    if (!rc && nmain) {
        strv objs = { 0 };
        for (int i = 0; i < nmain; i++) sv_push(&objs, J.v[i].obj);
        r->output = is_lib ? xprintf("dist/%s/lib%s.a", dir, p->output)
                  : is_shared ? xprintf("dist/%s/lib%s.so", dir, p->output)
                  : xprintf("dist/%s/%s%s", dir, p->output, exe_ext(p, cfg));
        rc = link_one(p, cfg, dir, o, &objs, r->output, is_lib, is_shared, any_cxx, &r->linked);
        sv_free(&objs);
    } else if (!rc && !nmain) {
        printf("no sources to build in %s\n", p->root);
    }

    if (!rc && o->tests && tests.n) {
        char err[512] = "";
        char *mainsrc = p->main ? xstrdup(p->main) : !strcmp(p->kind, "exe") ? find_main(&srcs, err, sizeof err) : NULL;
        if (*err) { fprintf(stderr, "hxide: %s\n", err); rc = -1; }
        strv objs = { 0 };
        int tcxx = 0;
        for (int i = 0; i < J.n; i++) {
            if (mainsrc && i < nmain && !strcmp(J.v[i].src, mainsrc)) continue;
            sv_push(&objs, J.v[i].obj);
            tcxx |= J.v[i].cxx;
        }
        r->hxci = hxci;                                    /* hxci finds run_tests_*, and names the suite from it */
        strv roots = { 0 };                                /* hxci: test files with a main of their own */
        for (int i = 0; hxci && i < tests.n; i++) if (hxtests_has_main(tests.v[i])) sv_push(&roots, tests.v[i]);
        if (roots.n < 2) {                                 /* one binary: everything */
            r->test_binary = hxci ? xprintf("build/%s/run_tests_%s%s", dir, p->name, exe_ext(p, cfg))
                                  : xprintf("build/%s/%s-tests%s", dir, p->name, exe_ext(p, cfg));
            int linked = 0;
            if (!rc) rc = link_one(p, cfg, dir, o, &objs, r->test_binary, 0, 0, tcxx, &linked);
            r->linked |= linked;
            if (hxci) sv_push(&r->test_binaries, r->test_binary);
        } else {                                           /* one each: its file, the others without a main, the project */
            strv names = { 0 };
            for (int k = 0; k < roots.n && !rc; k++) {
                const char *slash = strrchr(roots.v[k], '/'), *base = slash ? slash + 1 : roots.v[k];
                char *stem = xprintf("%.*s", (int)strcspn(base, "."), base);
                if (sv_has(&names, stem)) {
                    fprintf(stderr, "hxide: two test files make run_tests_%s: rename one (%s)\n", stem, roots.v[k]);
                    rc = -1;
                }
                strv mine = { 0 };
                for (int i = 0; i < objs.n; i++) {
                    const job *x = NULL;
                    for (int j = 0; j < J.n && !x; j++) if (!strcmp(J.v[j].obj, objs.v[i])) x = &J.v[j];
                    if (x && j_is_test(x, &tests) && sv_has(&roots, x->src) && strcmp(x->src, roots.v[k])) continue;
                    sv_push(&mine, objs.v[i]);
                }
                char *bin = xprintf("build/%s/run_tests_%s%s", dir, stem, exe_ext(p, cfg));
                int linked = 0;
                if (!rc) rc = link_one(p, cfg, dir, o, &mine, bin, 0, 0, tcxx, &linked);
                r->linked |= linked;
                sv_push_own(&r->test_binaries, bin);
                sv_push_own(&names, stem);
                sv_free(&mine);
            }
            r->test_binary = r->test_binaries.n ? xstrdup(r->test_binaries.v[0]) : NULL;
            sv_free(&names);
        }
        sv_free(&roots);
        sv_free(&objs);
        free(mainsrc);
    }
    free(runner);
    free(dir);
    jobs_free(&J);
    sv_free(&srcs);
    sv_free(&tests);
    return rc;
}

void build_result_free(build_result *r) {
    free(r->output);
    free(r->test_binary);
    sv_free(&r->test_binaries);
    memset(r, 0, sizeof *r);
}
