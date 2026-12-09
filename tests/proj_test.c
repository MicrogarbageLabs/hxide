// proj_test.c -- the project file and which files it picks (hxide's own unit tests: hxide test)
#define _XOPEN_SOURCE 700
#include "hxtest.h"
#include "proj.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

TEST(glob_star_stays_in_a_segment) {
    CHECK(glob_match("*.c", "main.c"));
    CHECK(!glob_match("*.c", "src/main.c"));
    CHECK(glob_match("src/*.c", "src/main.c"));
    CHECK(!glob_match("src/*.c", "src/a/main.c"));
    CHECK(glob_match("ma?n.c", "main.c"));
    CHECK(!glob_match("a?b", "a/b"));
}

TEST(glob_double_star_crosses_segments) {
    CHECK(glob_match("third_party/**", "third_party/x/y.c"));
    CHECK(glob_match("a/**/b.c", "a/b.c"));
    CHECK(glob_match("a/**/b.c", "a/x/y/b.c"));
    CHECK(!glob_match("a/**/b.c", "a/xb.c"));
    CHECK(glob_match("**/gen_*.c", "deep/down/gen_x.c"));
    CHECK(glob_match("**/gen_*.c", "gen_x.c"));
    CHECK(glob_match("src/**.c", "src/a/b.c"));
}

TEST(patterns_like_gitignore) {
    CHECK(pattern_matches("old.c", "src/deep/old.c"));          // no slash: any depth
    CHECK(pattern_matches("scratch", "scratch/a.c"));           // a directory's contents
    CHECK(pattern_matches("scratch/", "x/scratch/a.c"));        // directories only
    CHECK(!pattern_matches("a.c/", "a.c"));                     // ... not a file of that name
    CHECK(pattern_matches("/top.c", "top.c"));
    CHECK(!pattern_matches("/top.c", "sub/top.c"));             // anchored at the root
    CHECK(pattern_matches("src/legacy", "src/legacy/x/y.c"));
    CHECK(!pattern_matches("src/legacy", "lib/src/legacy/y.c"));   // a slash anchors it too
}

TEST(source_kinds) {
    CHECK(is_source_file("a.c") && is_source_file("a.cpp") && is_source_file("a.cc") && is_source_file("boot.S"));
    CHECK(!is_source_file("a.h") && !is_source_file("a.rs") && !is_source_file("Makefile"));
    CHECK(is_cxx_file("a.cpp") && is_cxx_file("a.cxx") && !is_cxx_file("a.c"));
}

TEST(split_words_quotes) {
    strv w = { 0 };
    split_words("-DNAME=\"a b\" 'c d'  e\\ f -O2", &w);
    REQUIRE(w.n == 4);
    CHECK_STR(w.v[0], "-DNAME=a b");
    CHECK_STR(w.v[1], "c d");
    CHECK_STR(w.v[2], "e f");
    CHECK_STR(w.v[3], "-O2");
    sv_free(&w);
}

static char dir[] = "/tmp/hxide-proj-XXXXXX";

static void put(const char *rel, const char *text) {
    char *f = xprintf("%s/%s", dir, rel);
    REQUIRE(write_file(f, text, strlen(text)) == 0);
    free(f);
}

TEST(loads_a_project_and_classifies) {
    REQUIRE(mkdtemp(dir));
    put("app.hxproj",
        "# a comment\n"
        "name = app   ; trailing comment\n"
        "kind = lib\n"
        "cflags = -Wall -DX=\"#not a comment\"\n"
        "exclude = third_party/**\n"
        "exclude = !third_party/keep.c\n"
        "exclude = *_old.c\n"
        "test = check/**\n"
        "[release]\n"
        "cflags = -O3\n");
    put("src/a.c", ""); put("src/b_old.c", ""); put("third_party/x.c", ""); put("third_party/keep.c", "");
    put("check/t.c", ""); put("build/obj/z.c", ""); put(".hidden/h.c", ""); put("notes.txt", "");
    project p;
    char err[256] = "";
    REQUIRE(proj_load(dir, &p, err, sizeof err) == 0);
    CHECK_STR(p.name, "app");
    CHECK_STR(p.kind, "lib");
    REQUIRE(p.base.cflags.n == 2);
    CHECK_STR(p.base.cflags.v[1], "-DX=#not a comment");
    CHECK(p.release.cflags.n == 1 && !strcmp(p.release.cflags.v[0], "-O3"));
    CHECK(p.debug.cflags.n == 2);                               // the default, -O0 -g3

    strv s = { 0 }, t = { 0 }, x = { 0 };
    proj_scan(&p, &s, &t, &x);
    CHECK_EQ(s.n, 2);
    CHECK(sv_has(&s, "src/a.c") && sv_has(&s, "third_party/keep.c"));
    CHECK(t.n == 1 && sv_has(&t, "check/t.c"));
    CHECK(sv_has(&x, "src/b_old.c") && sv_has(&x, "third_party/x.c"));
    CHECK(!sv_has(&x, "build/obj/z.c") && !sv_has(&s, ".hidden/h.c"));   // never sources, not listed
    CHECK_EQ(proj_classify(&p, "notes.txt"), FILE_OTHER);
    sv_free(&s); sv_free(&t); sv_free(&x);
    proj_free(&p);

    char *sub = xprintf("%s/src", dir);                         // found from below
    REQUIRE(proj_load(sub, &p, err, sizeof err) == 0);
    CHECK_STR(p.name, "app");
    proj_free(&p);
    free(sub);
    char *cmd = xprintf("rm -rf %s", dir);
    CHECK(system(cmd) == 0);
    free(cmd);
}

TEST(bad_project_files_say_where) {
    char d[] = "/tmp/hxide-bad-XXXXXX";
    REQUIRE(mkdtemp(d));
    char *f = xprintf("%s/x.hxproj", d);
    const char *bad[][2] = {
        { "kind = program\n", "kind is exe, lib or shared" },
        { "colour = blue\n", "unknown key 'colour'" },
        { "[debug]\nname = x\n", ":2: only cflags" },
        { "[profile]\n", "unknown section [profile]" },
        { "just words\n", ":1: expected key = value" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        REQUIRE(write_file(f, bad[i][0], strlen(bad[i][0])) == 0);
        project p;
        char err[512] = "";
        CHECK(proj_load(f, &p, err, sizeof err) != 0);
        if (!strstr(err, bad[i][1])) hxtest__fail_str(__FILE__, __LINE__, "error text", err, bad[i][1]);
    }
    unlink(f);
    rmdir(d);
    free(f);
}
