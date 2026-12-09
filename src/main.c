/* main.c -- the hxide command line: building, testing and cleaning a project.
 * The graphical IDE drives the same code; everything it does can run in CI. */
#define _XOPEN_SOURCE 700
#include "build.h"
#include "cargo.h"
#include "proj.h"
#include "test.h"
#include "ui/ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *USAGE =
    "usage: hxide [-p PROJECT] COMMAND [options]\n"
    "\n"
    "  ide [debug|release] [--open FILE[:LINE]] [--project PATH]... [--break FILE:LINE] [--watch EXPR] [--run build|test|debug]\n"
    "                                        open the window (also with no command)\n"
    "  build [debug|release] [-j N] [-v]     compile and link into dist/CONFIG/\n"
    "  test  [debug|release] [-j N] [-v] [--filter TEXT] [--junit FILE]\n"
    "                                        build, then run the unit tests (exit 1 if any fail)\n"
    "  rebuild [debug|release] [-j N] [-v]   clean that config, then build it\n"
    "  clean [debug|release]                 remove build/ and dist/ (or one config's part)\n"
    "  files                                 list the sources: src, test or excluded\n"
    "  init [NAME]                           write NAME.hxproj here\n"
    "\n"
    "PROJECT is a .hxproj file, a Cargo.toml or a directory; by default the one here or above.\n"
    "A Rust project (a Cargo.toml) is built with cargo, its output in build/cargo/ and dist/.\n"
    "HXIDE_CC, HXIDE_CXX and HXIDE_AR override the compilers (default clang, clang++, ar).\n";

static int usage(void) { fputs(USAGE, stderr); return 2; }

static int cmd_init(int argc, char **argv) {
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) return 1;
    const char *slash = strrchr(cwd, '/');
    const char *name = argc > 0 ? argv[0] : slash && slash[1] ? slash + 1 : "app";
    char *file = xprintf("%s.hxproj", name);
    if (!access(file, F_OK)) { fprintf(stderr, "hxide: %s is already here\n", file); free(file); return 1; }
    char *text = xprintf(
        "# %s -- every C/C++ file under this directory is built, except what `exclude` names.\n"
        "name    = %s\n"
        "kind    = exe              # exe | lib | shared\n"
        "std.c   = c17\n"
        "std.cxx = c++20\n"
        "cflags  = -Wall -Wextra\n"
        "# incdir  = include\n"
        "# libs    = m pthread\n"
        "# exclude = third_party/**\n"
        "# test    = tests/**       # (the default: tests/ and test/)\n"
        "\n"
        "[debug]\n"
        "cflags = -O0 -g3\n"
        "\n"
        "[release]\n"
        "cflags = -O2 -DNDEBUG\n", file, name);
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
    int rc = cargo_run(p, &bo, filter, &r, &t);
    if (rc < 0) fprintf(stderr, "hxide: build failed\n");
    else if (!bo.tests) printf("%s: %d compiled, %d up to date%s%s\n", bo.config, r.compiled, r.up_to_date,
                               r.output ? " -> " : "", r.output ? r.output : "");
    else if (junit && write_junit(junit, p->name, &t)) { fprintf(stderr, "hxide: can't write %s\n", junit); rc = 1; }
    build_result_free(&r);
    test_report_free(&t);
    return rc ? 1 : 0;
}

int main(int argc, char **argv) {
    rust_path_setup();
    const char *proj_path = ".";
    int i = 1;
    if (i + 1 < argc && !strcmp(argv[i], "-p")) { proj_path = argv[i + 1]; i += 2; }
    if (i < argc && (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))) return usage();
    if (i >= argc) return ui_main(proj_path, 0, NULL);
    const char *cmd = argv[i++];
    if (!strcmp(cmd, "ide")) return ui_main(proj_path, argc - i, argv + i);
    if (!strcmp(cmd, "init")) return cmd_init(argc - i, argv + i);

    build_opts o = { "debug", 0, 0, 0 };
    const char *filter = NULL, *junit = NULL;
    int config_given = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "debug") || !strcmp(a, "release")) { o.config = a; config_given = 1; }
        else if (!strcmp(a, "-v")) o.verbose = 1;
        else if (!strcmp(a, "-j") && i + 1 < argc) o.jobs = atoi(argv[++i]);
        else if (!strncmp(a, "-j", 2) && a[2]) o.jobs = atoi(a + 2);
        else if (!strcmp(a, "--filter") && i + 1 < argc) filter = argv[++i];
        else if (!strcmp(a, "--junit") && i + 1 < argc) junit = argv[++i];
        else { fprintf(stderr, "hxide: unknown option '%s'\n", a); return usage(); }
    }

    /* --junit is relative to where we were run from, not the project root */
    char *junit_abs = NULL;
    if (junit && junit[0] != '/') {
        char cwd[4096];
        if (getcwd(cwd, sizeof cwd)) junit_abs = xprintf("%s/%s", cwd, junit);
    }

    project p;
    char err[1024];
    if (proj_load(proj_path, &p, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); return 2; }
    if (chdir(p.root)) { perror(p.root); return 2; }

    int rc = 0;
    if (p.cargo) {
        rc = cargo_cmd(&p, cmd, &o, config_given, filter, junit_abs ? junit_abs : junit);
        free(junit_abs);
        proj_free(&p);
        return rc;
    }
    if (!strcmp(cmd, "files")) {
        strv s = { 0 }, t = { 0 }, x = { 0 };
        proj_scan(&p, &s, &t, &x);
        for (int k = 0; k < s.n; k++) printf("src      %s\n", s.v[k]);
        for (int k = 0; k < p.extern_src.n; k++) printf("extern   %s\n", p.extern_src.v[k]);
        for (int k = 0; k < t.n; k++) printf("test     %s\n", t.v[k]);
        for (int k = 0; k < x.n; k++) printf("excluded %s\n", x.v[k]);
        sv_free(&s); sv_free(&t); sv_free(&x);
    } else if (!strcmp(cmd, "clean")) {
        if (config_given) {
            char *a = xprintf("build/obj/%s", o.config), *b = xprintf("build/%s", o.config), *c = xprintf("dist/%s", o.config);
            rc = remove_tree(a) | remove_tree(b) | remove_tree(c);
            free(a); free(b); free(c);
        } else {
            rc = remove_tree("build") | remove_tree("dist");
        }
        if (rc) fprintf(stderr, "hxide: couldn't remove everything\n");
    } else if (!strcmp(cmd, "build") || !strcmp(cmd, "test") || !strcmp(cmd, "rebuild")) {
        if (!strcmp(cmd, "rebuild")) {                 /* everything of this config, from nothing */
            char *a = xprintf("build/obj/%s", o.config), *b = xprintf("build/%s", o.config), *c = xprintf("dist/%s", o.config);
            int bad = remove_tree(a) | remove_tree(b) | remove_tree(c);
            free(a); free(b); free(c);
            if (bad) { fprintf(stderr, "hxide: couldn't remove the old build\n"); proj_free(&p); free(junit_abs); return 1; }
        }
        o.tests = !strcmp(cmd, "test");
        build_result r;
        rc = build(&p, &o, &r);
        if (rc && r.failed) fprintf(stderr, "hxide: build failed (%d compiled, %d failed)\n", r.compiled, r.failed);
        else if (rc) fprintf(stderr, "hxide: build failed\n");
        else if (!o.tests) printf("%s: %d compiled, %d up to date%s%s\n", o.config, r.compiled, r.up_to_date,
                                  r.output ? " -> " : "", r.output ? r.output : "");
        else if (!r.test_binary) { printf("no tests (files under tests/ or test/, or set test = in the project)\n"); }
        else {
            test_report t;
            rc = run_tests(r.test_binary, o.config, filter, &t);
            if (rc >= 0 && (t.fail || t.crash)) {
                printf("\nfailed:\n");
                for (int k = 0; k < t.n; k++)
                    if (!strcmp(t.v[k].status, "fail") || !strcmp(t.v[k].status, "crash"))
                        printf("  %s (%s:%d): %s\n", t.v[k].name, t.v[k].file, t.v[k].line, t.v[k].message);
            }
            if (rc >= 0 && (junit_abs || junit)) {
                if (write_junit(junit_abs ? junit_abs : junit, p.name, &t)) { fprintf(stderr, "hxide: can't write %s\n", junit); rc = 1; }
            }
            if (rc < 0) rc = 2;
            test_report_free(&t);
        }
        build_result_free(&r);
    } else {
        fprintf(stderr, "hxide: unknown command '%s'\n", cmd);
        rc = 2;
    }
    free(junit_abs);
    proj_free(&p);
    return rc ? (rc == 2 ? 2 : 1) : 0;
}
