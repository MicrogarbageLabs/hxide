// model_test.c -- the window's model: file tree, exclude editing, diagnostics, text
#define _XOPEN_SOURCE 700
#include "hxtest.h"
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *mkproj(const char *projtext) {
    char *d = xstrdup("/tmp/hxide-model-XXXXXX");
    if (!mkdtemp(d)) return NULL;
    const char *files[] = { "src/a.c", "src/b.c", "src/util/u.c", "include/a.h", "tests/t.c", "old/x.c",
                            "README.md", "build/obj/z.o", ".git/HEAD", NULL };
    for (int i = 0; files[i]; i++) { char *f = xprintf("%s/%s", d, files[i]); write_file(f, "", 0); free(f); }
    char *pf = xprintf("%s/p.hxproj", d);
    write_file(pf, projtext, strlen(projtext));
    free(pf);
    return d;
}
static void rmproj(char *d) { char *c = xprintf("rm -rf %s", d); if (system(c)) { } free(c); free(d); }

TEST(file_tree_rows) {
    char *d = mkproj("name = p\nexclude = old/\n");
    REQUIRE(d);
    project p; char err[256];
    REQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    fnode *t = ftree_scan(&p, NULL), **rows;
    int n = ftree_rows(t, &rows);
    /* directories first, sorted; nothing expanded yet; build/ and .git hidden */
    REQUIRE(n == 6);
    CHECK_STR(rows[0]->name, "include"); CHECK_STR(rows[1]->name, "old"); CHECK_STR(rows[2]->name, "src");
    CHECK_STR(rows[3]->name, "tests"); CHECK_STR(rows[4]->name, "README.md"); CHECK_STR(rows[5]->name, "p.hxproj");
    free(rows);
    ftree_reveal(t, "src/util/u.c");
    n = ftree_rows(t, &rows);
    CHECK_EQ(n, 6 + 3 + 1);                          /* src's util, a.c, b.c; then util's u.c */
    CHECK_STR(rows[3]->rel, "src/util"); CHECK_STR(rows[4]->rel, "src/util/u.c"); CHECK_EQ(rows[4]->depth, 2);
    free(rows);
    CHECK_EQ(ftree_find(t, "old/x.c")->kind, FILE_EXCLUDED);
    CHECK_EQ(ftree_find(t, "tests/t.c")->kind, FILE_TEST);
    CHECK_EQ(ftree_find(t, "src/a.c")->kind, FILE_SOURCE);
    CHECK_EQ(ftree_find(t, "include/a.h")->kind, FILE_OTHER);
    fnode *t2 = ftree_scan(&p, t);                   /* rescanning keeps what was open */
    CHECK(ftree_find(t2, "src/util")->expanded && !ftree_find(t2, "old")->expanded);
    ftree_free(t); ftree_free(t2);
    proj_free(&p);
    rmproj(d);
}

static char *proj_text(const project *p) { return read_file(p->file, NULL); }

TEST(project_rows_leave_out_what_isnt_built) {
    char *d = mkproj("name = p\nexclude = old/\nsource = ../ext/far.c\n");
    REQUIRE(d);
    project p; char err[256];
    REQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    fnode *t = ftree_scan(&p, NULL), **rows;
    int n = ftree_project_rows(t, &rows);
    /* README.md isn't part of it; old/ is (excluded, to bring back); the outside group last, open */
    REQUIRE(n == 7);
    CHECK_STR(rows[0]->name, "include"); CHECK_STR(rows[1]->name, "old"); CHECK_STR(rows[2]->name, "src");
    CHECK_STR(rows[3]->name, "tests"); CHECK_STR(rows[4]->name, "p.hxproj");
    CHECK(rows[5]->outside && rows[5]->is_dir);
    CHECK_STR(rows[6]->rel, "../ext/far.c");
    CHECK_STR(rows[6]->name, "far.c");
    CHECK(rows[6]->outside && rows[6]->kind == FILE_SOURCE);
    free(rows);
    CHECK(is_header_file("a/b.hpp") && is_header_file("x.h") && !is_header_file("x.c"));
    ftree_free(t);
    proj_free(&p);
    rmproj(d);
}

TEST(excluding_and_back_with_few_lines) {
    char *d = mkproj("# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");
    REQUIRE(d);
    project p; char err[256] = "";
    REQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    REQUIRE(proj_set_excluded(&p, "src/b.c", 1, err, sizeof err) == 0);
    char *t = proj_text(&p);
    CHECK_STR(t, "# top\nname = p\nexclude = old/\nexclude = src/b.c\n\n[debug]\ncflags = -g\n");   /* in the top section */
    free(t);
    CHECK_EQ(proj_classify(&p, "src/b.c"), FILE_EXCLUDED);
    REQUIRE(proj_set_excluded(&p, "src/b.c", 0, err, sizeof err) == 0);
    t = proj_text(&p);
    CHECK_STR(t, "# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");   /* the line just goes */
    free(t);
    REQUIRE(proj_set_excluded(&p, "old/x.c", 0, err, sizeof err) == 0);       /* inside an excluded dir */
    t = proj_text(&p);
    CHECK_STR(t, "# top\nname = p\nexclude = old/\nexclude = !old/x.c\n\n[debug]\ncflags = -g\n");
    free(t);
    CHECK_EQ(proj_classify(&p, "old/x.c"), FILE_SOURCE);
    REQUIRE(proj_set_excluded(&p, "old/x.c", 1, err, sizeof err) == 0);       /* and back: the ! line goes */
    t = proj_text(&p);
    CHECK_STR(t, "# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");
    free(t);
    proj_free(&p);
    rmproj(d);
}

TEST(diagnostics) {
    diag d = diag_parse("src/main.c:12:5: error: expected ';' after expression");
    CHECK_EQ(d.kind, DIAG_ERROR); CHECK_STR(d.file, "src/main.c"); CHECK_EQ(d.line, 12); CHECK_EQ(d.col, 5);
    d = diag_parse("include/x.hpp:3:1: warning: unused variable 'y' [-Wunused-variable]");
    CHECK_EQ(d.kind, DIAG_WARNING); CHECK_STR(d.file, "include/x.hpp");
    d = diag_parse("In file included from src/a.c:2:");
    CHECK_EQ(d.kind, DIAG_NOTE); CHECK_STR(d.file, "src/a.c"); CHECK_EQ(d.line, 2);
    d = diag_parse("FAIL  wrong (0.4 ms): tests/add_test.c:6: CHECK_EQ(add(2, 2), 5) failed: 4 != 5");
    CHECK_EQ(d.kind, DIAG_FAIL); CHECK_STR(d.file, "tests/add_test.c"); CHECK_EQ(d.line, 6);
    d = diag_parse("  wrong (tests/add_test.c:6): tests/add_test.c:6: CHECK_EQ failed");
    CHECK_EQ(d.kind, DIAG_FAIL); CHECK_STR(d.file, "tests/add_test.c");
    CHECK_EQ(diag_parse("[3/7] cc  src/main.c").kind, DIAG_NONE);
    CHECK_EQ(diag_parse("PASS  adds (0.3 ms)").kind, DIAG_OK);
    CHECK_EQ(diag_parse("hxide: build failed (1 compiled, 1 failed)").kind, DIAG_ERROR);
    CHECK_EQ(diag_parse("/usr/bin/ld: main.o: in function `main':").kind, DIAG_NONE);
    d = diag_parse("/tmp/p/src/main.c:3:(.text+0x1a): undefined reference to `add'");
    CHECK_EQ(d.kind, DIAG_ERROR); CHECK_STR(d.file, "/tmp/p/src/main.c"); CHECK_EQ(d.line, 3);
    CHECK_EQ(diag_parse("clang: error: linker command failed with exit code 1").kind, DIAG_ERROR);
    CHECK_EQ(diag_parse("1 warning generated.").kind, DIAG_NONE);
    /* hxci's tests: an assert under its test, and what a failure blocked */
    d = diag_parse("        tests/net.c:11: check failed: echo(42) == 42 [41 vs 42]");
    CHECK_EQ(d.kind, DIAG_FAIL); CHECK_STR(d.file, "tests/net.c"); CHECK_EQ(d.line, 11);
    CHECK_EQ(diag_parse("  net/crashes (tests/net.c:41): killed by signal 11 (Segmentation fault)").kind, DIAG_FAIL);
    CHECK_EQ(diag_parse("BLOCKED net/after (net/init didn't pass)").kind, DIAG_WARNING);
    CHECK_EQ(diag_parse("TIMEOUT net/hangs (300.0 ms): killed after 300 ms, its timeout").kind, DIAG_ERROR);
    CHECK_EQ(diag_parse("3 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked").kind, DIAG_OK);
    CHECK(diag_parse("3 passed, 0 failed, 0 crashed, 0 skipped, 2 blocked").kind != DIAG_OK);
}

TEST(text_lines_and_tabs) {
    char *f = xstrdup("/tmp/hxide-text-XXXXXX");
    REQUIRE(mkdtemp(f));
    char *path = xprintf("%s/t.c", f);
    const char *src = "a\tb\r\n\t\tx\n\xc3\xa9\tz\nlast";
    write_file(path, src, strlen(src));
    textdoc d;
    REQUIRE(textdoc_load(&d, path) == 0);
    CHECK_EQ(d.nlines, 4);
    CHECK(!d.binary);
    buf b = { 0 };
    textdoc_line(&d, 0, 4, &b); CHECK_STR(b.s, "a   b");        /* \r\n cut, tab to column 4 */
    textdoc_line(&d, 1, 4, &b); CHECK_STR(b.s, "        x");
    textdoc_line(&d, 2, 4, &b); CHECK_STR(b.s, "\xc3\xa9   z");  /* é is one column */
    textdoc_line(&d, 3, 4, &b); CHECK_STR(b.s, "last");
    textdoc_line(&d, 9, 4, &b); CHECK_STR(b.s, "");
    buf_free(&b);
    textdoc_free(&d);
    write_file(path, "a\nb\n", 4);
    REQUIRE(textdoc_load(&d, path) == 0);
    CHECK_EQ(d.nlines, 2);                                      /* no empty line after the last newline */
    textdoc_free(&d);
    write_file(path, "\x7f" "ELF\0\0", 6);
    REQUIRE(textdoc_load(&d, path) == 0);
    CHECK(d.binary);
    textdoc_free(&d);
    char *c = xprintf("rm -rf %s", f); if (system(c)) { } free(c); free(path); free(f);
}

TEST(a_targets_excludes_go_in_its_section) {
    char *d = mkproj("name = p\n\n[target a]\nexclude = old/\n\n[target b]\ncflags = -g\n");
    REQUIRE(d);
    project p; char err[256] = "";
    REQUIRE(proj_load_target(d, "b", &p, err, sizeof err) == 0);
    REQUIRE(proj_set_excluded(&p, "src/b.c", 1, err, sizeof err) == 0);
    char *t = proj_text(&p);
    CHECK_STR(t, "name = p\n\n[target a]\nexclude = old/\n\n[target b]\ncflags = -g\nexclude = src/b.c\n");
    free(t);
    CHECK_STR(p.target, "b");                                     /* still the same target */
    proj_free(&p);
    REQUIRE(proj_load_target(d, "a", &p, err, sizeof err) == 0);
    CHECK_EQ(proj_classify(&p, "src/b.c"), FILE_SOURCE);          /* the other target's is its own */
    REQUIRE(proj_set_excluded(&p, "old/x.c", 0, err, sizeof err) == 0);
    t = proj_text(&p);
    CHECK_STR(t, "name = p\n\n[target a]\nexclude = old/\nexclude = !old/x.c\n\n[target b]\ncflags = -g\nexclude = src/b.c\n");
    free(t);
    proj_free(&p);
    rmproj(d);
}

TEST(folders_from_outside_show_at_the_top) {
    char *d = mkproj("");
    REQUIRE(d);
    const char *base = strrchr(d, '/') + 1;                       /* ../<this one's name>-ext: its own */
    char *e = xprintf("%s-ext", d), *x = xprintf("%s/lib.c", e), *rel = xprintf("../%s-ext", base);
    char *text = xprintf("name = p\nfolder = src %s\n", rel), *pf = xprintf("%s/p.hxproj", d);
    REQUIRE(write_file(pf, text, strlen(text)) == 0);
    char *rm = xprintf("rm -rf %s", e);
    REQUIRE(write_file(x, "", 0) == 0);
    project p; char err[256] = "";
    REQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    fnode *root = ftree_scan(&p, NULL), **rows;
    int n = ftree_project_rows(root, &rows);
    /* src, its files, the project file; not tests/, include/ or old/ */
    int saw_ext = 0, saw_lib = 0, saw_tests = 0, saw_hdr = 0;
    for (int i = 0; i < n; i++) {
        saw_ext |= rows[i]->ext_folder && !strcmp(rows[i]->name, rel);
        saw_lib |= starts_with(rows[i]->rel, rel) && ends_with(rows[i]->rel, "/lib.c") && rows[i]->kind == FILE_SOURCE;
        saw_tests |= !strcmp(rows[i]->rel, "tests");
        saw_hdr |= !strcmp(rows[i]->rel, "include/a.h");
    }
    CHECK(saw_ext && saw_lib);
    CHECK(!saw_tests && !saw_hdr);
    free(rows);
    ftree_free(root);
    proj_free(&p);
    if (system(rm)) { }
    free(rm); free(x); free(e); free(rel); free(text); free(pf);
    rmproj(d);
}

TEST(build_options_set_one_key_in_one_section) {
    const char *t =
        "name    = w\n"
        "cflags  = -Wall      # warnings\n"
        "cflags  = -Wextra\n"
        "libs    = m\n"
        "\n"
        "# ---- variants\n"
        "[target pro]\n"
        "defines = PRO\n"
        "\n"
        "[ target  lite ]\n"
        "\n"
        "[config size]\n"
        "cflags = -Os\n";
    char *v = proj_text_value(t, NULL, "cflags");
    CHECK_STR(v, "-Wall -Wextra");                         /* both lines, without the comment */
    free(v);
    CHECK(proj_text_value(t, "target pro", "cflags") == NULL);
    CHECK(proj_text_value(t, "target gone", "defines") == NULL);
    v = proj_text_value(t, "config size", "cflags"); CHECK_STR(v, "-Os"); free(v);

    char *n = proj_text_set(t, NULL, "cflags", "-Wall -Werror");   /* one line, its spacing and comment kept */
    CHECK(strstr(n, "cflags  = -Wall -Werror # warnings\n") != NULL);
    CHECK(strstr(n, "-Wextra") == NULL);
    char *n2 = proj_text_set(n, NULL, "defines", "A B=2");         /* new: after libs, not after the comment */
    CHECK(strstr(n2, "libs    = m\ndefines = A B=2\n\n# ---- variants") != NULL);
    free(n); n = proj_text_set(n2, "target pro", "defines", ""); free(n2);  /* "" takes it out */
    CHECK(strstr(n, "[target pro]\n\n") != NULL);
    n2 = proj_text_set(n, "target lite", "cc", "x86_64-w64-mingw32-gcc"); free(n);  /* an odd header still found */
    CHECK(strstr(n2, "[ target  lite ]\ncc = x86_64-w64-mingw32-gcc\n") != NULL);
    n = proj_text_set(n2, "config debug", "cflags", "-O0 -g3"); free(n2);   /* no [debug] yet: made at the end */
    CHECK(ends_with(n, "cflags = -Os\n\n[debug]\ncflags = -O0 -g3\n"));
    n2 = proj_text_set(n, "config debug", "ldflags", "-fsanitize=address"); free(n);
    CHECK(ends_with(n2, "[debug]\ncflags = -O0 -g3\nldflags = -fsanitize=address\n"));
    n = proj_text_set(n2, "config release", "cflags", ""); free(n2);         /* nothing to take out: no section made */
    CHECK(strstr(n, "[release]") == NULL);
    free(n);
}
