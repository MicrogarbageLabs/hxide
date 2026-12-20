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
    const flagset *rel = proj_config(&p, "release"), *dbg = proj_config(&p, "debug");
    REQUIRE(rel && dbg);
    CHECK(rel->cflags.n == 1 && !strcmp(rel->cflags.v[0], "-O3"));
    CHECK(dbg->cflags.n == 2);                                  // the default, -O0 -g3
    CHECK(!proj_config(&p, "size"));
    CHECK(!p.target && !p.targets.n);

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
        { "[config size]\nkind = lib\n", ":2: only cflags, cxxflags, ldflags, libs and defines go in a config" },
        { "[target a]\nbuild = cargo\n", ":2: build is the whole project's" },
        { "[target a]\nname = a/b\n", ":2: 'a/b' can't name a program" },
        { "[target a b]\n", "'a b' can't name a target" },
        { "[package a]\n[package a]\n", ":2: [package a] again" },
        { "[package a]\nfiles = x ->\n", ":2: '->' goes between a file and its new name" },
        { "[package a]\nfiles = x -> ../y\n", ":2: '../y' isn't a place in the package" },
        { "[package a]\narchive = rar\n", ":2: archive is tar.gz, zip or none" },
        { "[package a]\nfolder = a/b\n", ":2: 'a/b' can't name a folder" },
        { "[package a]\ncflags = -O2\n", ":2: a package takes targets, files, folder, archive, crlf and strip, not 'cflags'" },
        { "[target a]\n[target a]\n", ":2: [target a] again" },
        { "[target a]\ncolour = red\n", ":2: unknown key 'colour'" },   /* checked though it isn't the one loaded */
        { "[target a]\n[target b]\ncolour = red\n", ":3: unknown key 'colour'" },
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

TEST(targets_configs_and_folders) {
    char tdir[] = "/tmp/hxide-targets-XXXXXX";
    REQUIRE(mkdtemp(tdir));
    char *app = xprintf("%s/app", tdir);
    const char *files[] = { "app/src/main.c", "app/src/pro/extra.c", "app/tests/t.c", "app/other/o.c", "common/greet.c", NULL };
    for (int i = 0; files[i]; i++) { char *f = xprintf("%s/%s", tdir, files[i]); REQUIRE(write_file(f, "", 0) == 0); free(f); }
    char *pf = xprintf("%s/w.hxproj", app);
    const char *text =
        "name   = w\n"
        "folder = src tests ../common/\n"
        "defines = ALL\n"
        "[config size]\n"
        "cflags = -Os\n"
        "defines = SMALL\n"
        "[target basic]\n"
        "defines = BASIC\n"
        "exclude = src/pro/**\n"
        "[target pro]\n"
        "defines = PRO\n"
        "kind = lib\n";
    REQUIRE(write_file(pf, text, strlen(text)) == 0);
    project p;
    char err[512] = "";
    REQUIRE(proj_load(app, &p, err, sizeof err) == 0);          /* the first target, by default */
    CHECK_STR(p.target, "basic");
    REQUIRE(p.targets.n == 2);
    CHECK_STR(p.targets.v[1], "pro");
    REQUIRE(p.nconfigs == 3);
    CHECK_STR(p.configs[2].name, "size");
    CHECK(proj_config(&p, "size")->defines.n == 1);
    CHECK(proj_config(&p, "size")->cflags.n == 1);              /* no default for your own */
    CHECK(p.base.defines.n == 2 && !strcmp(p.base.defines.v[1], "BASIC"));
    CHECK_STR(p.kind, "exe");
    REQUIRE(p.folders.n == 3);
    CHECK_STR(p.folders.v[2], "../common");                      /* the slash dropped */
    strv s = { 0 }, t = { 0 }, x = { 0 };
    proj_scan(&p, &s, &t, &x);
    CHECK(s.n == 2 && sv_has(&s, "src/main.c") && sv_has(&s, "../common/greet.c"));
    CHECK(t.n == 1 && sv_has(&t, "tests/t.c"));
    CHECK(x.n == 1 && sv_has(&x, "src/pro/extra.c"));           /* this target leaves it out */
    CHECK_EQ(proj_classify(&p, "other/o.c"), FILE_OTHER);       /* not in a folder: not the project's */
    char *od = proj_outdir(&p, "size");
    CHECK_STR(od, "basic/size");
    free(od);
    sv_free(&s); sv_free(&t); sv_free(&x);
    proj_free(&p);

    REQUIRE(proj_load_target(app, "pro", &p, err, sizeof err) == 0);
    CHECK_STR(p.target, "pro");
    CHECK(p.base.defines.n == 2 && !strcmp(p.base.defines.v[1], "PRO"));
    CHECK_STR(p.kind, "lib");                                   /* a single value: the target's */
    CHECK_EQ(proj_classify(&p, "src/pro/extra.c"), FILE_SOURCE);
    proj_free(&p);

    CHECK(proj_load_target(app, "max", &p, err, sizeof err) != 0);
    if (!strstr(err, "no target 'max' (it has basic, pro)")) hxtest__fail_str(__FILE__, __LINE__, "error text", err, "no target 'max' (it has basic, pro)");
    free(pf); free(app);
    char *cmd = xprintf("rm -rf %s", tdir);
    CHECK(system(cmd) == 0);
    free(cmd);
}
