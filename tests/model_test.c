// model_test.c -- the window's model: file tree, exclude editing, diagnostics, text
#define _XOPEN_SOURCE 700
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "model"
#include "hxtests.h"
#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *mkproj(const char *projtext) {
    char *d = px_tmpdir("hxide-model");
    if (!d) return NULL;
    const char *files[] = { "src/a.c", "src/b.c", "src/util/u.c", "include/a.h", "tests/t.c", "old/x.c",
                            "README.md", "build/obj/z.o", ".git/HEAD", NULL };
    for (int i = 0; files[i]; i++) { char *f = xprintf("%s/%s", d, files[i]); write_file(f, "", 0); free(f); }
    char *pf = xprintf("%s/p.hxproj", d);
    write_file(pf, projtext, strlen(projtext));
    free(pf);
    return d;
}
static void rmproj(char *d) { remove_tree(d); free(d); }

HXTEST(file_tree_rows) {
    char *d = mkproj("name = p\nexclude = old/\n");
    HXREQUIRE(d);
    project p; char err[256];
    HXREQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    fnode *t = ftree_scan(&p, NULL), **rows;
    int n = ftree_rows(t, &rows);
    /* directories first, sorted; nothing expanded yet; build/ and .git hidden */
    HXREQUIRE(n == 6);
    HXCHECK_EQ_STR(rows[0]->name, "include"); HXCHECK_EQ_STR(rows[1]->name, "old"); HXCHECK_EQ_STR(rows[2]->name, "src");
    HXCHECK_EQ_STR(rows[3]->name, "tests"); HXCHECK_EQ_STR(rows[4]->name, "README.md"); HXCHECK_EQ_STR(rows[5]->name, "p.hxproj");
    free(rows);
    ftree_reveal(t, "src/util/u.c");
    n = ftree_rows(t, &rows);
    HXCHECK_EQ_INT(n, 6 + 3 + 1);                          /* src's util, a.c, b.c; then util's u.c */
    HXCHECK_EQ_STR(rows[3]->rel, "src/util"); HXCHECK_EQ_STR(rows[4]->rel, "src/util/u.c"); HXCHECK_EQ_INT(rows[4]->depth, 2);
    free(rows);
    HXCHECK_EQ_INT(ftree_find(t, "old/x.c")->kind, FILE_EXCLUDED);
    HXCHECK_EQ_INT(ftree_find(t, "tests/t.c")->kind, FILE_TEST);
    HXCHECK_EQ_INT(ftree_find(t, "src/a.c")->kind, FILE_SOURCE);
    HXCHECK_EQ_INT(ftree_find(t, "include/a.h")->kind, FILE_OTHER);
    fnode *t2 = ftree_scan(&p, t);                   /* rescanning keeps what was open */
    HXCHECK(ftree_find(t2, "src/util")->expanded && !ftree_find(t2, "old")->expanded);
    ftree_free(t); ftree_free(t2);
    proj_free(&p);
    rmproj(d);
}

static char *proj_text(const project *p) { return read_file(p->file, NULL); }

HXTEST(project_rows_leave_out_what_isnt_built) {
    char *d = mkproj("name = p\nexclude = old/\nsource = ../ext/far.c\n");
    HXREQUIRE(d);
    project p; char err[256];
    HXREQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    fnode *t = ftree_scan(&p, NULL), **rows;
    int n = ftree_project_rows(t, &rows);
    /* README.md isn't part of it; old/ is (excluded, to bring back); the outside group last, open */
    HXREQUIRE(n == 7);
    HXCHECK_EQ_STR(rows[0]->name, "include"); HXCHECK_EQ_STR(rows[1]->name, "old"); HXCHECK_EQ_STR(rows[2]->name, "src");
    HXCHECK_EQ_STR(rows[3]->name, "tests"); HXCHECK_EQ_STR(rows[4]->name, "p.hxproj");
    HXCHECK(rows[5]->outside && rows[5]->is_dir);
    HXCHECK_EQ_STR(rows[6]->rel, "../ext/far.c");
    HXCHECK_EQ_STR(rows[6]->name, "far.c");
    HXCHECK(rows[6]->outside && rows[6]->kind == FILE_SOURCE);
    free(rows);
    HXCHECK(is_header_file("a/b.hpp") && is_header_file("x.h") && !is_header_file("x.c"));
    ftree_free(t);
    proj_free(&p);
    rmproj(d);
}

HXTEST(excluding_and_back_with_few_lines) {
    char *d = mkproj("# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");
    HXREQUIRE(d);
    project p; char err[256] = "";
    HXREQUIRE(proj_load(d, &p, err, sizeof err) == 0);
    HXREQUIRE(proj_set_excluded(&p, "src/b.c", 1, err, sizeof err) == 0);
    char *t = proj_text(&p);
    HXCHECK_EQ_STR(t, "# top\nname = p\nexclude = old/\nexclude = src/b.c\n\n[debug]\ncflags = -g\n");   /* in the top section */
    free(t);
    HXCHECK_EQ_INT(proj_classify(&p, "src/b.c"), FILE_EXCLUDED);
    HXREQUIRE(proj_set_excluded(&p, "src/b.c", 0, err, sizeof err) == 0);
    t = proj_text(&p);
    HXCHECK_EQ_STR(t, "# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");   /* the line just goes */
    free(t);
    HXREQUIRE(proj_set_excluded(&p, "old/x.c", 0, err, sizeof err) == 0);       /* inside an excluded dir */
    t = proj_text(&p);
    HXCHECK_EQ_STR(t, "# top\nname = p\nexclude = old/\nexclude = !old/x.c\n\n[debug]\ncflags = -g\n");
    free(t);
    HXCHECK_EQ_INT(proj_classify(&p, "old/x.c"), FILE_SOURCE);
    HXREQUIRE(proj_set_excluded(&p, "old/x.c", 1, err, sizeof err) == 0);       /* and back: the ! line goes */
    t = proj_text(&p);
    HXCHECK_EQ_STR(t, "# top\nname = p\nexclude = old/\n\n[debug]\ncflags = -g\n");
    free(t);
    proj_free(&p);
    rmproj(d);
}

HXTEST(diagnostics) {
    diag d = diag_parse("src/main.c:12:5: error: expected ';' after expression");
    HXCHECK_EQ_INT(d.kind, DIAG_ERROR); HXCHECK_EQ_STR(d.file, "src/main.c"); HXCHECK_EQ_INT(d.line, 12); HXCHECK_EQ_INT(d.col, 5);
    d = diag_parse("include/x.hpp:3:1: warning: unused variable 'y' [-Wunused-variable]");
    HXCHECK_EQ_INT(d.kind, DIAG_WARNING); HXCHECK_EQ_STR(d.file, "include/x.hpp");
    d = diag_parse("In file included from src/a.c:2:");
    HXCHECK_EQ_INT(d.kind, DIAG_NOTE); HXCHECK_EQ_STR(d.file, "src/a.c"); HXCHECK_EQ_INT(d.line, 2);
    d = diag_parse("FAIL  wrong (0.4 ms): tests/add_test.c:6: CHECK_EQ(add(2, 2), 5) failed: 4 != 5");
    HXCHECK_EQ_INT(d.kind, DIAG_FAIL); HXCHECK_EQ_STR(d.file, "tests/add_test.c"); HXCHECK_EQ_INT(d.line, 6);
    d = diag_parse("  wrong (tests/add_test.c:6): tests/add_test.c:6: CHECK_EQ failed");
    HXCHECK_EQ_INT(d.kind, DIAG_FAIL); HXCHECK_EQ_STR(d.file, "tests/add_test.c");
    HXCHECK_EQ_INT(diag_parse("[3/7] cc  src/main.c").kind, DIAG_NONE);
    HXCHECK_EQ_INT(diag_parse("PASS  adds (0.3 ms)").kind, DIAG_OK);
    HXCHECK_EQ_INT(diag_parse("hxide: build failed (1 compiled, 1 failed)").kind, DIAG_ERROR);
    HXCHECK_EQ_INT(diag_parse("/usr/bin/ld: main.o: in function `main':").kind, DIAG_NONE);
    d = diag_parse("/tmp/p/src/main.c:3:(.text+0x1a): undefined reference to `add'");
    HXCHECK_EQ_INT(d.kind, DIAG_ERROR); HXCHECK_EQ_STR(d.file, "/tmp/p/src/main.c"); HXCHECK_EQ_INT(d.line, 3);
    HXCHECK_EQ_INT(diag_parse("clang: error: linker command failed with exit code 1").kind, DIAG_ERROR);
    d = diag_parse("C:\\p\\src\\main.c:3:5: error: expected ';'");       /* Windows: the drive's colon isn't the line's */
    HXCHECK_EQ_INT(d.kind, DIAG_ERROR); HXCHECK_EQ_STR(d.file, "C:\\p\\src\\main.c"); HXCHECK_EQ_INT(d.line, 3); HXCHECK_EQ_INT(d.col, 5);
    HXCHECK_EQ_INT(diag_parse("1 warning generated.").kind, DIAG_NONE);
    /* hxci's tests: an assert under its test, and what a failure blocked */
    d = diag_parse("        tests/net.c:11: check failed: echo(42) == 42 [41 vs 42]");
    HXCHECK_EQ_INT(d.kind, DIAG_FAIL); HXCHECK_EQ_STR(d.file, "tests/net.c"); HXCHECK_EQ_INT(d.line, 11);
    HXCHECK_EQ_INT(diag_parse("  net/crashes (tests/net.c:41): killed by signal 11 (Segmentation fault)").kind, DIAG_FAIL);
    HXCHECK_EQ_INT(diag_parse("BLOCKED net/after (net/init didn't pass)").kind, DIAG_WARNING);
    HXCHECK_EQ_INT(diag_parse("TIMEOUT net/hangs (300.0 ms): killed after 300 ms, its timeout").kind, DIAG_ERROR);
    HXCHECK_EQ_INT(diag_parse("3 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked").kind, DIAG_OK);
    HXCHECK(diag_parse("3 passed, 0 failed, 0 crashed, 0 skipped, 2 blocked").kind != DIAG_OK);
}

HXTEST(text_lines_and_tabs) {
    char *f = px_tmpdir("hxide-text");
    HXREQUIRE(f);
    char *path = xprintf("%s/t.c", f);
    const char *src = "a\tb\r\n\t\tx\n\xc3\xa9\tz\nlast";
    write_file(path, src, strlen(src));
    textdoc d;
    HXREQUIRE(textdoc_load(&d, path) == 0);
    HXCHECK_EQ_INT(d.nlines, 4);
    HXCHECK(!d.binary);
    buf b = { 0 };
    textdoc_line(&d, 0, 4, &b); HXCHECK_EQ_STR(b.s, "a   b");        /* \r\n cut, tab to column 4 */
    textdoc_line(&d, 1, 4, &b); HXCHECK_EQ_STR(b.s, "        x");
    textdoc_line(&d, 2, 4, &b); HXCHECK_EQ_STR(b.s, "\xc3\xa9   z");  /* é is one column */
    textdoc_line(&d, 3, 4, &b); HXCHECK_EQ_STR(b.s, "last");
    textdoc_line(&d, 9, 4, &b); HXCHECK_EQ_STR(b.s, "");
    buf_free(&b);
    textdoc_free(&d);
    write_file(path, "a\nb\n", 4);
    HXREQUIRE(textdoc_load(&d, path) == 0);
    HXCHECK_EQ_INT(d.nlines, 2);                                      /* no empty line after the last newline */
    textdoc_free(&d);
    write_file(path, "\x7f" "ELF\0\0", 6);
    HXREQUIRE(textdoc_load(&d, path) == 0);
    HXCHECK(d.binary);
    textdoc_free(&d);
    remove_tree(f); free(path); free(f);
}

HXTEST(a_targets_excludes_go_in_its_section) {
    char *d = mkproj("name = p\n\n[target a]\nexclude = old/\n\n[target b]\ncflags = -g\n");
    HXREQUIRE(d);
    project p; char err[256] = "";
    HXREQUIRE(proj_load_target(d, "b", &p, err, sizeof err) == 0);
    HXREQUIRE(proj_set_excluded(&p, "src/b.c", 1, err, sizeof err) == 0);
    char *t = proj_text(&p);
    HXCHECK_EQ_STR(t, "name = p\n\n[target a]\nexclude = old/\n\n[target b]\ncflags = -g\nexclude = src/b.c\n");
    free(t);
    HXCHECK_EQ_STR(p.target, "b");                                     /* still the same target */
    proj_free(&p);
    HXREQUIRE(proj_load_target(d, "a", &p, err, sizeof err) == 0);
    HXCHECK_EQ_INT(proj_classify(&p, "src/b.c"), FILE_SOURCE);          /* the other target's is its own */
    HXREQUIRE(proj_set_excluded(&p, "old/x.c", 0, err, sizeof err) == 0);
    t = proj_text(&p);
    HXCHECK_EQ_STR(t, "name = p\n\n[target a]\nexclude = old/\nexclude = !old/x.c\n\n[target b]\ncflags = -g\nexclude = src/b.c\n");
    free(t);
    proj_free(&p);
    rmproj(d);
}

HXTEST(folders_from_outside_show_at_the_top) {
    char *d = mkproj("");
    HXREQUIRE(d);
    const char *base = strrchr(d, '/') + 1;                       /* ../<this one's name>-ext: its own */
    char *e = xprintf("%s-ext", d), *x = xprintf("%s/lib.c", e), *rel = xprintf("../%s-ext", base);
    char *text = xprintf("name = p\nfolder = src %s\n", rel), *pf = xprintf("%s/p.hxproj", d);
    HXREQUIRE(write_file(pf, text, strlen(text)) == 0);
    char *rm = NULL;
    HXREQUIRE(write_file(x, "", 0) == 0);
    project p; char err[256] = "";
    HXREQUIRE(proj_load(d, &p, err, sizeof err) == 0);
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
    HXCHECK(saw_ext && saw_lib);
    HXCHECK(!saw_tests && !saw_hdr);
    free(rows);
    ftree_free(root);
    proj_free(&p);
    remove_tree(e);
    free(rm); free(x); free(e); free(rel); free(text); free(pf);
    rmproj(d);
}

HXTEST(build_options_set_one_key_in_one_section) {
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
    HXCHECK_EQ_STR(v, "-Wall -Wextra");                         /* both lines, without the comment */
    free(v);
    HXCHECK(proj_text_value(t, "target pro", "cflags") == NULL);
    HXCHECK(proj_text_value(t, "target gone", "defines") == NULL);
    v = proj_text_value(t, "config size", "cflags"); HXCHECK_EQ_STR(v, "-Os"); free(v);

    char *n = proj_text_set(t, NULL, "cflags", "-Wall -Werror");   /* one line, its spacing and comment kept */
    HXCHECK(strstr(n, "cflags  = -Wall -Werror # warnings\n") != NULL);
    HXCHECK(strstr(n, "-Wextra") == NULL);
    char *n2 = proj_text_set(n, NULL, "defines", "A B=2");         /* new: after libs, not after the comment */
    HXCHECK(strstr(n2, "libs    = m\ndefines = A B=2\n\n# ---- variants") != NULL);
    free(n); n = proj_text_set(n2, "target pro", "defines", ""); free(n2);  /* "" takes it out */
    HXCHECK(strstr(n, "[target pro]\n\n") != NULL);
    n2 = proj_text_set(n, "target lite", "cc", "x86_64-w64-mingw32-gcc"); free(n);  /* an odd header still found */
    HXCHECK(strstr(n2, "[ target  lite ]\ncc = x86_64-w64-mingw32-gcc\n") != NULL);
    n = proj_text_set(n2, "config debug", "cflags", "-O0 -g3"); free(n2);   /* no [debug] yet: made at the end */
    HXCHECK(ends_with(n, "cflags = -Os\n\n[debug]\ncflags = -O0 -g3\n"));
    n2 = proj_text_set(n, "config debug", "ldflags", "-fsanitize=address"); free(n);
    HXCHECK(ends_with(n2, "[debug]\ncflags = -O0 -g3\nldflags = -fsanitize=address\n"));
    n = proj_text_set(n2, "config release", "cflags", ""); free(n2);         /* nothing to take out: no section made */
    HXCHECK(strstr(n, "[release]") == NULL);
    free(n);
}

HXTESTS_MAIN()
