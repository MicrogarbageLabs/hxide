/* main.c -- the hxide command line: building, testing and cleaning a project.
 * The graphical IDE drives the same code; everything it does can run in CI. */
#define _XOPEN_SOURCE 700
#include "build.h"
#include "cargo.h"
#include "cubemx.h"
#include "dist.h"
#include "keil.h"
#include "proj.h"
#include "symidx.h"
#include "test.h"
#include "ui/ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *USAGE =
    "usage: hxide [-p PROJECT] COMMAND [options]\n"
    "\n"
    "  ide [CONFIG] [-t TARGET] [--open FILE[:LINE]] [--project PATH]... [--break FILE:LINE] [--watch EXPR] [--run build|test|debug]\n"
    "                                        open the window (also with no command)\n"
    "  build [CONFIG] [-j N] [-v]            compile and link into dist/CONFIG/\n"
    "  test  [CONFIG] [-j N] [-v] [--filter TEXT] [--junit FILE]\n"
    "                                        build, then run the unit tests (exit 1 if any fail)\n"
    "  rebuild [CONFIG] [-j N] [-v]          clean that config, then build it\n"
    "  clean [CONFIG]                        remove build/ and what hxide made in dist/ (or one config's part)\n"
    "  files                                 list the sources: src, test or excluded\n"
    "  targets                               list the project's targets (variants) and configs\n"
    "  symbols [NAME]                        where each function, variable, type and macro is defined\n"
    "                                        and declared (or only NAME's), from hxide's own index\n"
    "  init [NAME]                           write NAME.hxproj here\n"
    "  dist [CONFIG] [--package NAME]       make the [package]s: their targets built (release by default)\n"
    "                                        and stripped, their files, dist/packages/FOLDER/ and .tar.gz or .zip\n"
    "  keil [CONFIG] [-o FILE]               write (or update) NAME.uvprojx for Keil µVision 5:\n"
    "                                        one µVision target per target, with CONFIG's flags\n"
    "  import cubemx [DIR] [--gcc]           write (or update) NAME.hxproj from STM32CubeMX's CMake project in DIR:\n"
    "                                        a target per core, built with clang (--gcc: CubeMX's arm-none-eabi-gcc)\n"
    "\n"
    "CONFIG is debug (the default), release, or a [config NAME] of the project's.\n"
    "With targets, -t TARGET picks one (default: the first) and --all-targets does each in turn;\n"
    "their output goes in dist/TARGET/CONFIG/.\n"
    "PROJECT is a .hxproj file, a Cargo.toml or a directory; by default the one here or above.\n"
    "A Rust project (a Cargo.toml) is built with cargo, its output in build/cargo/ and dist/.\n"
    "HXIDE_CC, HXIDE_CXX and HXIDE_AR pick the compilers when the project doesn't (default clang, clang++, ar).\n"
    "A toolchain/ folder beside hxide (a release's clang, lld, lldb-dap and clangd) comes first in PATH.\n"
    "A Windows (MinGW) target's tests run under wine when it's installed; HXIDE_WINE=none stops that.\n";

static int usage(void) { fputs(USAGE, stderr); return 2; }

/* what runs Windows test programs here: HXIDE_WINE (none: nothing), else wine if it's installed */
static const char *wine_cmd(void) {
#ifdef _WIN32
    return NULL;                                       /* they're this system's own */
#endif
    const char *w = getenv("HXIDE_WINE");
    if (w && *w) return strcmp(w, "none") && find_in_path(w) ? w : NULL;
    return find_in_path("wine") ? "wine" : NULL;
}

/* import cubemx [DIR] [--gcc] */
static int cmd_import(int argc, char **argv) {
    if (argc < 1 || strcmp(argv[0], "cubemx")) { fprintf(stderr, "hxide: import what? (hxide import cubemx [DIR])\n"); return 2; }
    const char *dir = ".";
    int compiler = CUBEMX_CLANG;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--gcc")) compiler = CUBEMX_GCC;
        else if (argv[i][0] != '-') dir = argv[i];
        else { fprintf(stderr, "hxide: import cubemx: unknown option '%s'\n", argv[i]); return 2; }
    }
    cubemx_result r;
    char err[1024];
    if (cubemx_import(dir, compiler, &r, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); return 1; }
    printf("%s %s: ", r.created ? "wrote" : "updated", r.file);
    for (int i = 0; i < r.targets.n; i++) printf("%s%s", i ? ", " : "", r.targets.v[i]);
    printf(" (%s)\n", compiler == CUBEMX_GCC ? "arm-none-eabi-gcc" : "clang");
    for (int i = 0; i < r.notes.n; i++) printf("note: %s\n", r.notes.v[i]);
    cubemx_result_free(&r);
    return 0;
}

static int cmd_init(int argc, char **argv) {
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) return 1;
    const char *slash = strrchr(cwd, '/');
    const char *name = argc > 0 ? argv[0] : slash && slash[1] ? slash + 1 : "app";
    char *file = xprintf("%s.hxproj", name);
    if (!access(file, F_OK)) { fprintf(stderr, "hxide: %s is already here\n", file); free(file); return 1; }
    char *text = proj_template(name);
    int rc = write_file(file, text, strlen(text));
    if (!rc) printf("wrote %s\n", file);
    free(text); free(file);
    return rc ? 1 : 0;
}

/* a Rust project: cargo does the work */
static int cargo_cmd(const project *p, const char *cmd, const build_opts *o, int config_given,
                     const char *filter, const char *junit) {
    if (!strcmp(cmd, "files")) {
        strv s = { 0 }, t = { 0 };
        proj_scan(p, &s, &t, NULL);
        for (int k = 0; k < s.n; k++) printf("src      %s\n", s.v[k]);
        for (int k = 0; k < t.n; k++) printf("test     %s\n", t.v[k]);
        sv_free(&s); sv_free(&t);
        return 0;
    }
    if (!strcmp(cmd, "clean") || !strcmp(cmd, "rebuild")) {
        int rc = cargo_clean(p, config_given || !strcmp(cmd, "rebuild") ? o->config : NULL);
        if (rc) { fprintf(stderr, "hxide: couldn't remove everything\n"); return 1; }
        if (!strcmp(cmd, "clean")) return 0;
    }
    if (strcmp(cmd, "build") && strcmp(cmd, "test") && strcmp(cmd, "rebuild")) {
        fprintf(stderr, "hxide: unknown command '%s'\n", cmd);
        return 2;
    }
    build_opts bo = *o;
    bo.tests = !strcmp(cmd, "test");
    build_result r;
    test_report t;
    strv saved = { 0 };
    if (bo.tests) proj_env(p, &saved);                     /* env = in the project, for the tests */
    int rc = cargo_run(p, &bo, filter, &r, &t);
    proj_env_restore(&saved);
    if (rc < 0) fprintf(stderr, "hxide: build failed\n");
    else if (!bo.tests) printf("%s: %d compiled, %d up to date%s%s\n", bo.config, r.compiled, r.up_to_date,
                               r.output ? " -> " : "", r.output ? r.output : "");
    else if (junit && write_junit(junit, p->name, &t)) { fprintf(stderr, "hxide: can't write %s\n", junit); rc = 1; }
    build_result_free(&r);
    test_report_free(&t);
    return rc ? 1 : 0;
}

/* a Windows program, on a system that isn't Windows */
static int foreign_exe(const char *bin) {
#ifdef _WIN32
    (void)bin;
    return 0;
#else
    return bin && ends_with(bin, ".exe");
#endif
}

/* a Windows test program: says it runs under wine, and if its path is too long for Windows */
static void wine_note(const char *bin) {
    if (!foreign_exe(bin)) return;
    printf("running %s under %s\n", bin, wine_cmd());
    char abs[4096];                                    /* Windows programs can't open a path longer than 259 */
    if (realpath(bin, abs) && strlen(abs) + 2 > 259)
        printf("note: %s is %zu characters from /: Windows may not find it (move the project somewhere shorter)\n",
               bin, strlen(abs) + 2);
}

/* after a test run: the failures, then what they blocked; the JUnit file. rc: the run's; returns the command's */
static int report(const project *p, test_report *t, int rc, const char *junit) {
    for (int pass = 0; rc >= 0 && pass < 2; pass++) {
        if (pass ? !t->blocked : !(t->fail || t->crash)) continue;
        printf(pass ? "\nblocked (a test they need didn't pass):\n" : "\nfailed:\n");
        for (int k = 0; k < t->n; k++)
            if (pass ? !strcmp(t->v[k].status, "blocked") : !strcmp(t->v[k].status, "fail") || !strcmp(t->v[k].status, "crash"))
                printf("  %s (%s:%d): %s\n", t->v[k].name, t->v[k].file, t->v[k].line, t->v[k].message);
    }
    if (rc >= 0 && junit && write_junit(junit, p->name, t)) { fprintf(stderr, "hxide: can't write %s\n", junit); rc = 1; }
    test_report_free(t);
    return rc < 0 ? 2 : rc;
}

/* every target's tests as one set, the way hxci runs a project's test programs: each target's are built,
   then all of them run together, so a test may depend on one in another target's program. Targets whose
   tests aren't hxci's run on their own, as they're built. */
static int test_all(const project *p, const build_opts *op, const char *filter, const char *junit) {
    int nt = p->targets.n, rc = 0;
    project *qs = xmalloc(sizeof *qs * (size_t)nt);
    int *ok = xmalloc(sizeof *ok * (size_t)nt);
    strv paths = { 0 }, dirs = { 0 };
    int *of = NULL;                                    /* each program's target */
    for (int k = 0; k < nt; k++) {
        char err[1024];
        ok[k] = !proj_load_target(p->file, p->targets.v[k], &qs[k], err, sizeof err);
        if (!ok[k]) { fprintf(stderr, "hxide: %s\n", err); rc = 2; continue; }
        printf("%s== %s\n", k ? "\n" : "", p->targets.v[k]);
        fflush(stdout);
        strv src = { 0 }, tst = { 0 };                 /* no tests: nothing to build for them */
        proj_scan(&qs[k], &src, &tst, NULL);
        int none = !tst.n;
        sv_free(&src); sv_free(&tst);
        if (none) { printf("no tests\n"); continue; }
        build_opts o = *op;
        o.tests = 1;
        build_result r;
        char *dir = proj_outdir(&qs[k], o.config);
        if (build(&qs[k], &o, &r)) { fprintf(stderr, "hxide: %s didn't build\n", p->targets.v[k]); if (!rc) rc = 1; }
        else if (!r.test_binary) printf("no tests\n");
        else if (foreign_exe(r.test_binary) && !wine_cmd()) printf("%s's tests are Windows programs: install wine to run them here\n", p->targets.v[k]);
        else if (!r.hxci) {                            /* hxtest.h's: on its own, now */
            wine_note(r.test_binary);
            tests_run_with(wine_cmd());
            test_report t;
            strv saved = { 0 };
            proj_env(&qs[k], &saved);
            int r1 = report(&qs[k], &t, run_tests(r.test_binary, dir, filter, &t), NULL);
            proj_env_restore(&saved);
            if (r1 > rc) rc = r1;
        } else {
            for (int b = 0; b < r.test_binaries.n; b++) {
                sv_push(&paths, r.test_binaries.v[b]);
                sv_push(&dirs, dir);
                of = xrealloc(of, sizeof *of * (size_t)paths.n);
                of[paths.n - 1] = k;
            }
        }
        free(dir);
        build_result_free(&r);
    }
    if (paths.n) {
        printf("\n== every target's tests, as one set\n");
        for (int b = 0; b < paths.n; b++) wine_note(paths.v[b]);
        fflush(stdout);
        tests_run_with(wine_cmd());
        hxbin *bins = xmalloc(sizeof *bins * (size_t)paths.n);
        for (int b = 0; b < paths.n; b++) bins[b] = (hxbin){ paths.v[b], dirs.v[b], &qs[of[b]].env };
        test_report t;
        int r1 = report(p, &t, run_hxtests(bins, paths.n, filter, &t), junit);
        if (r1 > rc) rc = r1;
        free(bins);
    }
    for (int k = 0; k < nt; k++) if (ok[k]) proj_free(&qs[k]);
    free(qs); free(ok); free(of);
    sv_free(&paths); sv_free(&dirs);
    return rc;
}

/* one command on one project (one target of it); 0 ok, 1 failed, 2 can't */
static int one(project *p, const char *cmd, build_opts *op, int config_given, const char *filter, const char *junit) {
    build_opts o = *op;
    int rc = 0;
    char *dir = proj_outdir(p, o.config);
    if (!strcmp(cmd, "files")) {
        strv s = { 0 }, t = { 0 }, x = { 0 };
        proj_scan(p, &s, &t, &x);
        for (int k = 0; k < s.n; k++) printf("src      %s\n", s.v[k]);
        for (int k = 0; k < p->extern_src.n; k++) printf("extern   %s\n", p->extern_src.v[k]);
        for (int k = 0; k < t.n; k++) printf("test     %s\n", t.v[k]);
        for (int k = 0; k < x.n; k++) printf("excluded %s\n", x.v[k]);
        sv_free(&s); sv_free(&t); sv_free(&x);
    } else if (!strcmp(cmd, "clean")) {
        if (config_given || p->target) {               /* one config's part, or one target's */
            char *d = config_given ? xstrdup(dir) : xstrdup(p->target);
            char *a = xprintf("build/obj/%s", d), *b = xprintf("build/%s", d), *c = xprintf("dist/%s", d);
            rc = remove_tree(a) | remove_tree(b) | remove_tree(c);
            free(a); free(b); free(c); free(d);
        } else {
            rc = remove_tree("build") | proj_clean_dist(p);   /* not dist/ whole: the project may keep files there */
        }
        if (rc) fprintf(stderr, "hxide: couldn't remove everything\n");
    } else if (!strcmp(cmd, "build") || !strcmp(cmd, "test") || !strcmp(cmd, "rebuild")) {
        if (!proj_config(p, o.config)) {
            fprintf(stderr, "hxide: no config '%s' (", o.config);
            for (int k = 0; k < p->nconfigs; k++) fprintf(stderr, "%s%s", k ? ", " : "", p->configs[k].name);
            fprintf(stderr, ")\n");
            free(dir);
            return 2;
        }
        if (!strcmp(cmd, "rebuild")) {                 /* everything of this config, from nothing */
            char *a = xprintf("build/obj/%s", dir), *b = xprintf("build/%s", dir), *c = xprintf("dist/%s", dir);
            int bad = remove_tree(a) | remove_tree(b) | remove_tree(c);
            free(a); free(b); free(c);
            if (bad) { fprintf(stderr, "hxide: couldn't remove the old build\n"); free(dir); return 1; }
        }
        o.tests = !strcmp(cmd, "test");
        build_result r;
        rc = build(p, &o, &r);
        if (rc && r.failed) fprintf(stderr, "hxide: build failed (%d compiled, %d failed)\n", r.compiled, r.failed);
        else if (rc) fprintf(stderr, "hxide: build failed\n");
        else if (!o.tests) printf("%s: %d compiled, %d up to date%s%s\n", dir, r.compiled, r.up_to_date,
                                  r.output ? " -> " : "", r.output ? r.output : "");
        else if (!r.test_binary) { printf("no tests (files under tests/ or test/, or set test = in the project)\n"); }
        else if (foreign_exe(r.test_binary) && !wine_cmd()) {   /* built by MinGW, and no wine to run it */
            printf("%s is a Windows program: install wine to run its tests here (or set HXIDE_WINE), or run them on Windows\n",
                   r.test_binary);
        } else {
            for (int k = 0; k < r.test_binaries.n; k++) wine_note(r.test_binaries.v[k]);
            if (!r.hxci) wine_note(r.test_binary);
            tests_run_with(wine_cmd());
            test_report t;
            strv saved = { 0 };
            proj_env(p, &saved);                               /* env = in the project */
            if (r.hxci) {
                hxbin *bins = xmalloc(sizeof *bins * (size_t)r.test_binaries.n);
                for (int k = 0; k < r.test_binaries.n; k++) bins[k] = (hxbin){ r.test_binaries.v[k], dir, &p->env };
                rc = run_hxtests(bins, r.test_binaries.n, filter, &t);
                free(bins);
            } else {
                rc = run_tests(r.test_binary, dir, filter, &t);
            }
            proj_env_restore(&saved);
            rc = report(p, &t, rc, junit);
        }
        build_result_free(&r);
    } else {
        fprintf(stderr, "hxide: unknown command '%s'\n", cmd);
        rc = 2;
    }
    free(dir);
    return rc;
}

int main(int argc, char **argv) {
    toolchain_path_setup();
    rust_path_setup();
    const char *proj_path = ".";
    int i = 1;
    if (i + 1 < argc && !strcmp(argv[i], "-p")) { proj_path = argv[i + 1]; i += 2; }
    if (i < argc && (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))) return usage();
    if (i >= argc) return ui_main(proj_path, 0, NULL);
    const char *cmd = argv[i++];
    if (!strcmp(cmd, "ide")) return ui_main(proj_path, argc - i, argv + i);
    if (!strcmp(cmd, "init")) return cmd_init(argc - i, argv + i);
    if (!strcmp(cmd, "import")) return cmd_import(argc - i, argv + i);

    build_opts o = { "debug", 0, 0, 0 };
    const char *filter_name = NULL;
    const char *filter = NULL, *junit = NULL, *target = NULL, *out = NULL, *package = NULL;
    int config_given = 0, all_targets = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-v")) o.verbose = 1;
        else if (!strcmp(a, "-j") && i + 1 < argc) o.jobs = atoi(argv[++i]);
        else if (!strncmp(a, "-j", 2) && a[2]) o.jobs = atoi(a + 2);
        else if ((!strcmp(a, "-t") || !strcmp(a, "--target")) && i + 1 < argc) target = argv[++i];
        else if (!strcmp(a, "--all-targets")) all_targets = 1;
        else if (!strcmp(a, "--filter") && i + 1 < argc) filter = argv[++i];
        else if (!strcmp(a, "--junit") && i + 1 < argc) junit = argv[++i];
        else if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "--package") && i + 1 < argc) package = argv[++i];
        else if (a[0] != '-' && !strcmp(cmd, "symbols") && !filter_name) filter_name = a;
        else if (a[0] != '-' && !config_given) { o.config = a; config_given = 1; }
        else { fprintf(stderr, "hxide: unknown option '%s'\n", a); return usage(); }
    }

    /* --junit is relative to where we were run from, not the project root */
    char *junit_abs = NULL, *out_abs = NULL, cwd[4096];
    if (getcwd(cwd, sizeof cwd)) {
        if (junit && junit[0] != '/') junit_abs = xprintf("%s/%s", cwd, junit);
        if (out && out[0] != '/') out_abs = xprintf("%s/%s", cwd, out);
    }

    project p;
    char err[1024];
    if (proj_load_target(proj_path, target, &p, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); free(junit_abs); free(out_abs); return 2; }
    if (chdir(p.root)) { perror(p.root); return 2; }

    int rc = 0;
    if (p.cargo) {
        rc = cargo_cmd(&p, cmd, &o, config_given, filter, junit_abs ? junit_abs : junit);
    } else if (!strcmp(cmd, "dist")) {
        if (!config_given) o.config = "release";          /* what's handed out */
        rc = dist(&p, &o, package);
    } else if (!strcmp(cmd, "keil")) {
        keil_result kr;
        if (keil_export(p.file, o.config, out_abs ? out_abs : out, &kr, err, sizeof err)) {
            fprintf(stderr, "hxide: %s\n", err);
            rc = 2;
        } else {
            size_t nr = strlen(p.root);                   /* inside the project: as a path from its root */
            const char *shown = !strncmp(kr.file, p.root, nr) && kr.file[nr] == '/' ? kr.file + nr + 1 : kr.file;
            printf("%s %s: ", kr.created ? "wrote" : "updated", shown);
            for (int k = 0; k < kr.targets.n; k++) printf("%s%s", k ? ", " : "", kr.targets.v[k]);
            printf(" (%s's flags)\n", o.config);
            for (int k = 0; k < kr.added.n; k++) printf("added target %s, its device and settings copied from the first\n", kr.added.v[k]);
            for (int k = 0; k < kr.notes.n; k++) printf("note: %s\n", kr.notes.v[k]);
            keil_result_free(&kr);
        }
    } else if (!strcmp(cmd, "symbols")) {
        symidx x;
        sx_init(&x);
        fnode *tree = ftree_scan(&p, NULL);
        sx_refresh_project(&x, &p, tree);
        int shown = 0;
        for (int f = 0; f < x.nfiles; f++)
            for (int k = 0; k < x.nsyms; k++) {
                const sym *s = &x.syms[k];
                if (s->file != f || (filter_name && strcmp(s->name, filter_name))) continue;
                printf("%s:%d:%d: %s %s %s\n", x.files[f].path, s->line + 1, s->col + 1, sx_kind_name(s->kind),
                       s->def ? "def" : "decl", s->name);
                shown++;
            }
        fprintf(stderr, "%d symbol%s in %d files\n", shown, shown == 1 ? "" : "s", x.nfiles);
        if (filter_name && !shown) rc = 1;
        ftree_free(tree);
        sx_free(&x);
    } else if (!strcmp(cmd, "targets")) {
        for (int k = 0; k < p.targets.n; k++) {           /* each with what it builds, when that isn't the project's name */
            project q;
            if (proj_load_target(p.file, p.targets.v[k], &q, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); rc = 2; break; }
            char what[300] = "";
            if (strcmp(q.output, q.name) || strcmp(q.kind, "exe"))
                snprintf(what, sizeof what, " -> %s%s%s", !strcmp(q.kind, "exe") ? "" : "lib", q.output,
                         !strcmp(q.kind, "lib") ? ".a" : !strcmp(q.kind, "shared") ? ".so" : "");
            printf("target   %s%s%s\n", p.targets.v[k], what, k ? "" : "  (the default)");
            proj_free(&q);
        }
        for (int k = 0; k < p.nconfigs; k++) printf("config   %s\n", p.configs[k].name);
        for (int k = 0; k < p.npackages; k++) {
            const ppackage *pk = &p.packages[k];
            printf("package  %s: %s", pk->name, pk->folder ? pk->folder : "");
            if (!pk->folder) printf("%s-%s", p.name, pk->name);
            for (int t = 0; t < pk->targets.n; t++) printf("%s%s", t ? ", " : " (", pk->targets.v[t]);
            printf("%s\n", pk->targets.n ? ")" : "");
        }
    } else if (all_targets && p.targets.n && !strcmp(cmd, "test")) {
        rc = test_all(&p, &o, filter, junit_abs ? junit_abs : junit);
    } else if (all_targets && p.targets.n && strcmp(cmd, "files")) {
        strv names = { 0 }, failed = { 0 };
        sv_append(&names, &p.targets);
        for (int k = 0; k < names.n && rc != 2; k++) {
            project q;
            if (proj_load_target(p.file, names.v[k], &q, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); rc = 2; break; }
            printf("%s== %s\n", k ? "\n" : "", names.v[k]);
            fflush(stdout);
            char *jt = junit ? xprintf("%s.%s.xml", junit_abs ? junit_abs : junit, names.v[k]) : NULL;
            int r1 = one(&q, cmd, &o, config_given, filter, jt);
            if (r1) sv_push(&failed, names.v[k]);
            if (r1 && !rc) rc = r1;
            if (r1 == 2) rc = 2;
            free(jt);
            proj_free(&q);
        }
        if (names.n > 1 && strcmp(cmd, "clean")) {       /* the end of a long run: how it went, all told */
            printf("\n%d of %d targets %s", names.n - failed.n, names.n, !strcmp(cmd, "test") ? "passed" : "built");
            for (int k = 0; k < failed.n; k++) printf("%s%s", k ? ", " : "; not: ", failed.v[k]);
            printf("\n");
        }
        sv_free(&names); sv_free(&failed);
    } else {
        rc = one(&p, cmd, &o, config_given, filter, junit_abs ? junit_abs : junit);
    }
    free(junit_abs); free(out_abs);
    proj_free(&p);
    return rc ? (rc == 2 ? 2 : 1) : 0;
}
