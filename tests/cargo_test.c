// cargo_test.c -- reading cargo test's output, and finding a Rust project
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "cargo"
#include "hxtests.h"
#include "cargo.h"
#include "proj.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void feed(libtest *s, test_report *r, const char *text) {
    char *t = xstrdup(text);
    for (char *line = t, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        libtest_line(s, line, r);
        if (!next) break;
    }
    free(t);
}

HXTEST(reads_results_and_where_tests_panicked) {
    libtest s = { 0 };
    test_report r = { 0 };
    feed(&s, &r,
        "     Running unittests src/main.rs (build/cargo/debug/deps/rs-8fd2)\n"
        "\n"
        "running 3 tests\n"
        "test shapes::tests::slow ... ignored, takes a minute\n"
        "test shapes::tests::rect_area ... ok\n"
        "test shapes::tests::circle_area ... FAILED\n"
        "\n"
        "failures:\n"
        "\n"
        "---- shapes::tests::circle_area stdout ----\n"
        "\n"
        "thread 'shapes::tests::circle_area' (358131) panicked at src/shapes.rs:21:24:\n"
        "assertion `left == right` failed\n"
        "  left: 3.14159\n"
        " right: 3.0\n"
        "note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\n"
        "\n"
        "\n"
        "failures:\n"
        "    shapes::tests::circle_area\n"
        "\n"
        "test result: FAILED. 1 passed; 1 failed; 1 ignored; 0 measured; 0 filtered out; finished in 0.00s\n"
        "   Doc-tests rs\n"
        "\n"
        "running 1 test\n"
        "test src/lib.rs - double (line 3) ... ok\n");
    libtest_end(&s, &r);
    HXREQUIRE(r.n == 4);
    HXCHECK(s.ran);
    HXCHECK_EQ_INT(r.pass, 2);
    HXCHECK_EQ_INT(r.fail, 1);
    HXCHECK_EQ_INT(r.skip, 1);
    HXCHECK_EQ_STR(r.v[0].message, "takes a minute");
    HXCHECK_EQ_STR(r.v[1].file, "src/main.rs");                   /* a pass: the target it's in */
    HXCHECK_EQ_STR(r.v[2].name, "shapes::tests::circle_area");
    HXCHECK_EQ_STR(r.v[2].file, "src/shapes.rs");                 /* a failure: where it panicked */
    HXCHECK_EQ_INT(r.v[2].line, 21);
    HXCHECK_EQ_STR(r.v[2].message, "assertion `left == right` failed; left: 3.14159; right: 3.0");
    HXCHECK_EQ_STR(r.v[3].file, "src/lib.rs");                    /* a doctest: where it's written */
    HXCHECK_EQ_INT(r.v[3].line, 3);
    test_report_free(&r);
}

HXTEST(a_failed_doctest_keeps_its_place) {
    libtest s = { 0 };
    test_report r = { 0 };
    feed(&s, &r,
        "running 1 test\n"
        "test src/lib.rs - double (line 7) ... FAILED\n"
        "\n"
        "failures:\n"
        "\n"
        "---- src/lib.rs - double (line 7) stdout ----\n"
        "Test executable failed (exit status: 101).\n"
        "\n"
        "stderr:\n"
        "\n"
        "thread 'main' (1) panicked at src/lib.rs:5:1:\n"
        "assertion failed: double(2) == 5\n"
        "\n"
        "failures:\n"
        "    src/lib.rs - double (line 7)\n");
    libtest_end(&s, &r);
    HXREQUIRE(r.n == 1);
    HXCHECK_EQ_STR(r.v[0].file, "src/lib.rs");
    HXCHECK_EQ_INT(r.v[0].line, 7);                               /* the doctest, not the line in its own made-up file */
    HXCHECK(strstr(r.v[0].message, "Test executable failed") != NULL);
    test_report_free(&r);
}

HXTEST(a_cargo_toml_is_a_project) {
    char t[] = "/tmp/hxide-cargo-XXXXXX";
    HXREQUIRE(mkdtemp(t));
    char *toml = xprintf("%s/Cargo.toml", t), *main_rs = xprintf("%s/src/main.rs", t), *deep = xprintf("%s/src/deep", t);
    const char *m = "[package]\nname = \"hello-rs\"\nversion = \"0.1.0\"\n\n[dependencies]\nname = \"not this\"\n";
    HXREQUIRE(write_file(toml, m, strlen(m)) == 0);
    HXREQUIRE(write_file(main_rs, "fn main() {}\n", 13) == 0);
    HXREQUIRE(mkdirs(deep) == 0);
    project p;
    char err[512];
    HXREQUIRE(proj_load(deep, &p, err, sizeof err) == 0);       /* found from a folder inside it */
    HXCHECK(p.cargo);
    HXCHECK_EQ_STR(p.name, "hello-rs");
    HXCHECK_EQ_STR(p.kind, "exe");
    HXCHECK_EQ_STR(p.root, t);
    HXCHECK_EQ_INT(proj_classify(&p, "src/main.rs"), FILE_SOURCE);
    HXCHECK_EQ_INT(proj_classify(&p, "tests/it.rs"), FILE_TEST);
    HXCHECK_EQ_INT(proj_classify(&p, "target/debug/build/x/out/gen.rs"), FILE_OTHER);
    HXCHECK_EQ_INT(proj_classify(&p, "src/helper.c"), FILE_OTHER);   /* a build.rs's C isn't ours to build */
    proj_free(&p);

    remove(main_rs);                                        /* only a library */
    HXREQUIRE(proj_load(toml, &p, err, sizeof err) == 0);
    HXCHECK_EQ_STR(p.kind, "lib");
    proj_free(&p);

    char *hx = xprintf("%s/hello.hxproj", t);               /* a .hxproj beside it wins, and can say cargo */
    HXREQUIRE(write_file(hx, "build = cargo\nargs = -v\n", 24) == 0);
    HXREQUIRE(proj_load(t, &p, err, sizeof err) == 0);
    HXCHECK(p.cargo);
    HXCHECK_EQ_STR(p.name, "hello-rs");
    HXCHECK_EQ_INT(p.args.n, 1);
    proj_free(&p);
    remove_tree(t);
    free(toml); free(main_rs); free(deep); free(hx);
}

HXTESTS_MAIN()
