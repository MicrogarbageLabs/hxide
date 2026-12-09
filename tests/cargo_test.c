// cargo_test.c -- reading cargo test's output, and finding a Rust project
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "hxtest.h"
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

TEST(reads_results_and_where_tests_panicked) {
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
    REQUIRE(r.n == 4);
    CHECK(s.ran);
    CHECK_EQ(r.pass, 2);
    CHECK_EQ(r.fail, 1);
    CHECK_EQ(r.skip, 1);
    CHECK_STR(r.v[0].message, "takes a minute");
    CHECK_STR(r.v[1].file, "src/main.rs");                   /* a pass: the target it's in */
    CHECK_STR(r.v[2].name, "shapes::tests::circle_area");
    CHECK_STR(r.v[2].file, "src/shapes.rs");                 /* a failure: where it panicked */
    CHECK_EQ(r.v[2].line, 21);
    CHECK_STR(r.v[2].message, "assertion `left == right` failed; left: 3.14159; right: 3.0");
    CHECK_STR(r.v[3].file, "src/lib.rs");                    /* a doctest: where it's written */
    CHECK_EQ(r.v[3].line, 3);
    test_report_free(&r);
}

TEST(a_failed_doctest_keeps_its_place) {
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
    REQUIRE(r.n == 1);
    CHECK_STR(r.v[0].file, "src/lib.rs");
    CHECK_EQ(r.v[0].line, 7);                               /* the doctest, not the line in its own made-up file */
    CHECK(strstr(r.v[0].message, "Test executable failed") != NULL);
    test_report_free(&r);
}

TEST(a_cargo_toml_is_a_project) {
    char t[] = "/tmp/hxide-cargo-XXXXXX";
    REQUIRE(mkdtemp(t));
    char *toml = xprintf("%s/Cargo.toml", t), *main_rs = xprintf("%s/src/main.rs", t), *deep = xprintf("%s/src/deep", t);
    const char *m = "[package]\nname = \"hello-rs\"\nversion = \"0.1.0\"\n\n[dependencies]\nname = \"not this\"\n";
    REQUIRE(write_file(toml, m, strlen(m)) == 0);
    REQUIRE(write_file(main_rs, "fn main() {}\n", 13) == 0);
    REQUIRE(mkdirs(deep) == 0);
    project p;
    char err[512];
    REQUIRE(proj_load(deep, &p, err, sizeof err) == 0);       /* found from a folder inside it */
    CHECK(p.cargo);
    CHECK_STR(p.name, "hello-rs");
    CHECK_STR(p.kind, "exe");
    CHECK_STR(p.root, t);
    CHECK_EQ(proj_classify(&p, "src/main.rs"), FILE_SOURCE);
    CHECK_EQ(proj_classify(&p, "tests/it.rs"), FILE_TEST);
    CHECK_EQ(proj_classify(&p, "target/debug/build/x/out/gen.rs"), FILE_OTHER);
    CHECK_EQ(proj_classify(&p, "src/helper.c"), FILE_OTHER);   /* a build.rs's C isn't ours to build */
    proj_free(&p);

    remove(main_rs);                                        /* only a library */
    REQUIRE(proj_load(toml, &p, err, sizeof err) == 0);
    CHECK_STR(p.kind, "lib");
    proj_free(&p);

    char *hx = xprintf("%s/hello.hxproj", t);               /* a .hxproj beside it wins, and can say cargo */
    REQUIRE(write_file(hx, "build = cargo\nargs = -v\n", 24) == 0);
    REQUIRE(proj_load(t, &p, err, sizeof err) == 0);
    CHECK(p.cargo);
    CHECK_STR(p.name, "hello-rs");
    CHECK_EQ(p.args.n, 1);
    proj_free(&p);
    remove_tree(t);
    free(toml); free(main_rs); free(deep); free(hx);
}
