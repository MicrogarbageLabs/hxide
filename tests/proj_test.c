// proj_test.c -- the project file and which files it picks (hxide's own unit tests: hxide test)
#define _XOPEN_SOURCE 700
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "proj"
#include "hxtests.h"
#include "proj.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

HXTEST(glob_star_stays_in_a_segment) {
    HXCHECK(glob_match("*.c", "main.c"));
    HXCHECK(!glob_match("*.c", "src/main.c"));
    HXCHECK(glob_match("src/*.c", "src/main.c"));
    HXCHECK(!glob_match("src/*.c", "src/a/main.c"));
    HXCHECK(glob_match("ma?n.c", "main.c"));
    HXCHECK(!glob_match("a?b", "a/b"));
}

HXTEST(glob_double_star_crosses_segments) {
    HXCHECK(glob_match("third_party/**", "third_party/x/y.c"));
    HXCHECK(glob_match("a/**/b.c", "a/b.c"));
    HXCHECK(glob_match("a/**/b.c", "a/x/y/b.c"));
    HXCHECK(!glob_match("a/**/b.c", "a/xb.c"));
    HXCHECK(glob_match("**/gen_*.c", "deep/down/gen_x.c"));
    HXCHECK(glob_match("**/gen_*.c", "gen_x.c"));
    HXCHECK(glob_match("src/**.c", "src/a/b.c"));
}

HXTEST(patterns_like_gitignore) {
    HXCHECK(pattern_matches("old.c", "src/deep/old.c"));          // no slash: any depth
    HXCHECK(pattern_matches("scratch", "scratch/a.c"));           // a directory's contents
    HXCHECK(pattern_matches("scratch/", "x/scratch/a.c"));        // directories only
    HXCHECK(!pattern_matches("a.c/", "a.c"));                     // ... not a file of that name
    HXCHECK(pattern_matches("/top.c", "top.c"));
    HXCHECK(!pattern_matches("/top.c", "sub/top.c"));             // anchored at the root
    HXCHECK(pattern_matches("src/legacy", "src/legacy/x/y.c"));
    HXCHECK(!pattern_matches("src/legacy", "lib/src/legacy/y.c"));   // a slash anchors it too
}

HXTEST(source_kinds) {
    HXCHECK(is_source_file("a.c") && is_source_file("a.cpp") && is_source_file("a.cc") && is_source_file("boot.S"));
    HXCHECK(!is_source_file("a.h") && !is_source_file("a.rs") && !is_source_file("Makefile"));
    HXCHECK(is_cxx_file("a.cpp") && is_cxx_file("a.cxx") && !is_cxx_file("a.c"));
}

HXTEST(split_words_quotes) {
    strv w = { 0 };
    split_words("-DNAME=\"a b\" 'c d'  e\\ f -O2", &w);
    HXREQUIRE(w.n == 4);
    HXCHECK_EQ_STR(w.v[0], "-DNAME=a b");
    HXCHECK_EQ_STR(w.v[1], "c d");
    HXCHECK_EQ_STR(w.v[2], "e f");
    HXCHECK_EQ_STR(w.v[3], "-O2");
    sv_free(&w);
}

static char *dir;

static void put(const char *rel, const char *text) {
    char *f = xprintf("%s/%s", dir, rel);
    HXREQUIRE(write_file(f, text, strlen(text)) == 0);
    free(f);
}

HXTEST(loads_a_project_and_classifies) {
    HXREQUIRE((dir = px_tmpdir("hxide-proj")));
    put("app.hxproj",
        "# a comment\n"
        "name = app   # trailing comment\n"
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
    HXREQUIRE(proj_load(dir, &p, err, sizeof err) == 0);
    HXCHECK_EQ_STR(p.name, "app");
    HXCHECK_EQ_STR(p.kind, "lib");
    HXREQUIRE(p.base.cflags.n == 2);
    HXCHECK_EQ_STR(p.base.cflags.v[1], "-DX=#not a comment");
    const flagset *rel = proj_config(&p, "release"), *dbg = proj_config(&p, "debug");
    HXREQUIRE(rel && dbg);
    HXCHECK(rel->cflags.n == 1 && !strcmp(rel->cflags.v[0], "-O3"));
    HXCHECK(dbg->cflags.n == 2);                                  // the default, -O0 -g3
    HXCHECK(!proj_config(&p, "size"));
    HXCHECK(!p.target && !p.targets.n);

    strv s = { 0 }, t = { 0 }, x = { 0 };
    proj_scan(&p, &s, &t, &x);
    HXCHECK_EQ_INT(s.n, 2);
    HXCHECK(sv_has(&s, "src/a.c") && sv_has(&s, "third_party/keep.c"));
    HXCHECK(t.n == 1 && sv_has(&t, "check/t.c"));
    HXCHECK(sv_has(&x, "src/b_old.c") && sv_has(&x, "third_party/x.c"));
    HXCHECK(!sv_has(&x, "build/obj/z.c") && !sv_has(&s, ".hidden/h.c"));   // never sources, not listed
    HXCHECK_EQ_INT(proj_classify(&p, "notes.txt"), FILE_OTHER);
    sv_free(&s); sv_free(&t); sv_free(&x);
    proj_free(&p);

    char *sub = xprintf("%s/src", dir);                         // found from below
    HXREQUIRE(proj_load(sub, &p, err, sizeof err) == 0);
    HXCHECK_EQ_STR(p.name, "app");
    proj_free(&p);
    free(sub);
    char *cmd = NULL;
    HXCHECK(remove_tree(dir) == 0); free(dir);
    free(cmd);
}

HXTEST(bad_project_files_say_where) {
    char *d = px_tmpdir("hxide-bad");
    HXREQUIRE(d);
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
        HXREQUIRE(write_file(f, bad[i][0], strlen(bad[i][0])) == 0);
        project p;
        char err[512] = "";
        HXCHECK(proj_load(f, &p, err, sizeof err) != 0);
        if (!strstr(err, bad[i][1])) hxtests_note("error text: %s (wanted %s)", err, bad[i][1]);
        HXCHECK(strstr(err, bad[i][1]) != NULL);
    }
    unlink(f);
    rmdir(d); free(d);
    free(f);
}

HXTEST(targets_configs_and_folders) {
    char *tdir = px_tmpdir("hxide-targets");
    HXREQUIRE(tdir);
    char *app = xprintf("%s/app", tdir);
    const char *files[] = { "app/src/main.c", "app/src/pro/extra.c", "app/tests/t.c", "app/other/o.c", "common/greet.c", NULL };
    for (int i = 0; files[i]; i++) { char *f = xprintf("%s/%s", tdir, files[i]); HXREQUIRE(write_file(f, "", 0) == 0); free(f); }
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
    HXREQUIRE(write_file(pf, text, strlen(text)) == 0);
    project p;
    char err[512] = "";
    HXREQUIRE(proj_load(app, &p, err, sizeof err) == 0);          /* the first target, by default */
    HXCHECK_EQ_STR(p.target, "basic");
    HXREQUIRE(p.targets.n == 2);
    HXCHECK_EQ_STR(p.targets.v[1], "pro");
    HXREQUIRE(p.nconfigs == 3);
    HXCHECK_EQ_STR(p.configs[2].name, "size");
    HXCHECK(proj_config(&p, "size")->defines.n == 1);
    HXCHECK(proj_config(&p, "size")->cflags.n == 1);              /* no default for your own */
    HXCHECK(p.base.defines.n == 2 && !strcmp(p.base.defines.v[1], "BASIC"));
    HXCHECK_EQ_STR(p.kind, "exe");
    HXREQUIRE(p.folders.n == 3);
    HXCHECK_EQ_STR(p.folders.v[2], "../common");                      /* the slash dropped */
    strv s = { 0 }, t = { 0 }, x = { 0 };
    proj_scan(&p, &s, &t, &x);
    HXCHECK(s.n == 2 && sv_has(&s, "src/main.c") && sv_has(&s, "../common/greet.c"));
    HXCHECK(t.n == 1 && sv_has(&t, "tests/t.c"));
    HXCHECK(x.n == 1 && sv_has(&x, "src/pro/extra.c"));           /* this target leaves it out */
    HXCHECK_EQ_INT(proj_classify(&p, "other/o.c"), FILE_OTHER);       /* not in a folder: not the project's */
    char *od = proj_outdir(&p, "size");
    HXCHECK_EQ_STR(od, "basic/size");
    free(od);
    sv_free(&s); sv_free(&t); sv_free(&x);
    proj_free(&p);

    HXREQUIRE(proj_load_target(app, "pro", &p, err, sizeof err) == 0);
    HXCHECK_EQ_STR(p.target, "pro");
    HXCHECK(p.base.defines.n == 2 && !strcmp(p.base.defines.v[1], "PRO"));
    HXCHECK_EQ_STR(p.kind, "lib");                                   /* a single value: the target's */
    HXCHECK_EQ_INT(proj_classify(&p, "src/pro/extra.c"), FILE_SOURCE);
    proj_free(&p);

    HXCHECK(proj_load_target(app, "max", &p, err, sizeof err) != 0);
    if (!strstr(err, "no target 'max' (it has basic, pro)")) hxtests_note("error text: %s", err);
    HXCHECK(strstr(err, "no target 'max' (it has basic, pro)") != NULL);
    free(pf); free(app);
    char *cmd = NULL;
    HXCHECK(remove_tree(tdir) == 0); free(tdir);
    free(cmd);
}

/* NAME.exe is for Windows programs, whatever system builds them */
HXTEST(exe_goes_by_what_its_built_for) {
    static const struct { const char *cc, *cflag, *ldflag; int on_linux, on_windows; } t[] = {
        { "clang",                          NULL, NULL,                               0, 1 },
        { "clang-23",                       NULL, NULL,                               0, 1 },
        { "C:/msys64/ucrt64/bin/gcc.exe",   NULL, NULL,                               0, 1 },
        { "x86_64-w64-mingw32-gcc",         NULL, NULL,                               1, 1 },
        { "x86_64-w64-mingw32-gcc-14",      NULL, NULL,                               1, 1 },
        { "arm-none-eabi-gcc",              NULL, NULL,                               0, 0 },
        { "C:\\riscv\\bin\\riscv-none-elf-gcc.exe", NULL, NULL,                      0, 0 },
        { "/usr/bin/aarch64-linux-gnu-gcc-14", NULL, NULL,                            0, 0 },
        { "clang", "--target=riscv32-unknown-elf", "--target=riscv32-unknown-elf",    0, 0 },
        { "clang", "--target=riscv32-unknown-elf", NULL,                              0, 0 },
        { "clang", "--target=x86_64-w64-windows-gnu", NULL,                           1, 1 },
        { "clang", "-Wall",                 "-static",                                0, 1 },
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        project p = { 0 };
        p.cc = (char *)t[i].cc;
        if (t[i].cflag) sv_push(&p.base.cflags, t[i].cflag);
        if (t[i].ldflag) sv_push(&p.base.ldflags, t[i].ldflag);
        hxtests_note("%s %s", t[i].cc, t[i].cflag ? t[i].cflag : "");
        HXCHECK_EQ_INT(proj_makes_exe(&p, "debug", 0), t[i].on_linux);
        HXCHECK_EQ_INT(proj_makes_exe(&p, "debug", 1), t[i].on_windows);
        sv_free(&p.base.cflags); sv_free(&p.base.ldflags);
    }

    pconfig dbg = { 0 };                                             /* "-target T", and a configuration's own */
    dbg.name = (char *)"debug";
    project p = { 0 };
    p.cc = (char *)"clang";
    p.configs = &dbg; p.nconfigs = 1;
    sv_push(&p.base.cflags, "--target=x86_64-w64-windows-gnu");
    sv_push(&dbg.f.cflags, "-target"); sv_push(&dbg.f.cflags, "thumbv7m-none-eabi");
    HXCHECK_EQ_INT(proj_makes_exe(&p, "debug", 1), 0);
    sv_free(&p.base.cflags); sv_free(&dbg.f.cflags);
}

HXTESTS_MAIN()
