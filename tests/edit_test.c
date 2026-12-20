// edit_test.c -- the text model: typing, undo, indenting, moving, finding, saving
#define _XOPEN_SOURCE 700
#include "hxtest.h"
#include "edit.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static editor E;
static void set(const char *s) { ed_free(&E); ed_init(&E); ed_set_text(&E, s, strlen(s)); }
static char *T;
static const char *text(void) { free(T); T = ed_text(&E, NULL); return T; }
static void type(const char *s) { for (; *s; s++) { if (*s == '\n') ed_newline(&E); else ed_insert(&E, s, 1); } }
static void at(int line, int col) { ed_set_cursor(&E, (epos){ line, col }, 0); }

TEST(typing_and_undo_by_words) {
    set("");
    type("int x");
    CHECK_STR(text(), "int x");
    CHECK(ed_modified(&E));
    ed_undo(&E); CHECK_STR(text(), "int");          /* " x" was its own step: a space starts one */
    ed_undo(&E); CHECK_STR(text(), "");
    CHECK(!ed_modified(&E));
    ed_redo(&E); CHECK_STR(text(), "int");
    ed_redo(&E); CHECK_STR(text(), "int x");
    CHECK_EQ(E.cur.col, 5);
    ed_undo(&E);
    type("y");                                       /* a new edit ends redo */
    CHECK_EQ(ed_redo(&E), 0);
    CHECK_STR(text(), "inty");
}

TEST(selection_replaced_and_restored) {
    set("hello world");
    E.anchor = (epos){ 0, 0 }; E.cur = (epos){ 0, 5 };
    type("bye");
    CHECK_STR(text(), "bye world");
    ed_undo(&E);
    CHECK_STR(text(), "hello world");
    CHECK(E.anchor.col == 0 && E.cur.col == 5);     /* the selection comes back too */
    size_t n;
    char *s = ed_sel_text(&E, &n);
    CHECK_STR(s, "hello");
    free(s);
}

TEST(newline_keeps_indent_and_opens_braces) {
    set("    if (x) {}");
    at(0, 12);                                       /* between { and } */
    ed_newline(&E);
    CHECK_STR(text(), "    if (x) {\n        \n    }");
    CHECK(E.cur.line == 1 && E.cur.col == 8);
    type("y;\nz;");
    CHECK_STR(text(), "    if (x) {\n        y;\n        z;\n    }");
    ed_undo(&E); ed_undo(&E); ed_undo(&E); ed_undo(&E);
    CHECK_STR(text(), "    if (x) {}");
}

TEST(backspace_soft_tabs_and_lines) {
    set("    a\n        x");
    at(1, 8);
    ed_backspace(&E, 0);
    CHECK_STR(text(), "    a\n    x");              /* back to the previous stop */
    at(0, 0);
    set("a\nb");
    at(1, 0);
    ed_backspace(&E, 0);
    CHECK_STR(text(), "ab");
    CHECK(E.cur.line == 0 && E.cur.col == 1);
    ed_delete(&E, 0);
    CHECK_STR(text(), "a");
    set("foo bar_baz");
    at(0, 11);
    ed_backspace(&E, 1);
    CHECK_STR(text(), "foo ");
}

TEST(tab_indents_lines) {
    set("a\n  b\n\nc");
    E.anchor = (epos){ 0, 0 }; E.cur = (epos){ 3, 1 };
    ed_tab(&E, 0);
    CHECK_STR(text(), "  a\n    b\n\n  c");          /* the file's own indent (2), blank lines left alone */
    ed_tab(&E, 1);
    CHECK_STR(text(), "a\n  b\n\nc");
    ed_undo(&E);
    CHECK_STR(text(), "  a\n    b\n\n  c");          /* one step */
    set("\tx");
    CHECK_STR(E.indent, "\t");
    at(0, 2);
    ed_tab(&E, 0);
    CHECK_STR(text(), "\tx\t");
}

TEST(toggle_comment) {
    set("  a();\n\n  b();");
    ed_select_all(&E);
    ed_toggle_comment(&E, "// ");
    CHECK_STR(text(), "  // a();\n\n  // b();");
    ed_toggle_comment(&E, "// ");
    CHECK_STR(text(), "  a();\n\n  b();");
}

TEST(moving_by_words_lines_and_utf8) {
    set("abc  def_g(1)\n\xc3\xa9\tz");
    at(0, 0);
    ed_move(&E, M_WORD_RIGHT, 0); CHECK_EQ(E.cur.col, 5);
    ed_move(&E, M_WORD_RIGHT, 0); CHECK_EQ(E.cur.col, 10);
    ed_move(&E, M_WORD_LEFT, 0);  CHECK_EQ(E.cur.col, 5);
    ed_move(&E, M_END, 1);        CHECK(E.anchor.col == 5 && E.cur.col == 13);
    at(1, 0);
    ed_move(&E, M_RIGHT, 0);      CHECK_EQ(E.cur.col, 2);   /* é is two bytes, one step */
    CHECK_EQ(ed_vis_col(&E, 1, 3), 4);                      /* the tab goes to column 4 */
    CHECK_EQ(ed_col_at_vis(&E, 1, 4), 3);
    at(0, 12);
    ed_move(&E, M_DOWN, 0);       CHECK(E.cur.line == 1 && E.cur.col == 4);   /* as near column 12 as it gets */
    ed_move(&E, M_UP, 0);         CHECK_EQ(E.cur.col, 12);                     /* and back where it was aimed */
    set("    x");
    at(0, 5);
    ed_move(&E, M_HOME, 0); CHECK_EQ(E.cur.col, 4);
    ed_move(&E, M_HOME, 0); CHECK_EQ(E.cur.col, 0);
}

TEST(select_word_and_line) {
    set("int some_name = 2;\nnext");
    ed_select_word(&E, (epos){ 0, 6 });
    size_t n; char *s = ed_sel_text(&E, &n);
    CHECK_STR(s, "some_name"); free(s);
    ed_select_line(&E, 0);
    s = ed_sel_text(&E, &n);
    CHECK_STR(s, "int some_name = 2;\n"); free(s);
}

TEST(find_wraps_both_ways) {
    set("Foo foo\nbar foo\nfoobar");
    at(0, 0);
    CHECK(ed_find(&E, "foo", 0) == 0 && E.anchor.line == 0 && E.anchor.col == 0);      /* any case */
    CHECK(ed_find(&E, "foo", 0) == 0 && E.anchor.col == 4);
    CHECK(ed_find(&E, "foo", 0) == 0 && E.anchor.line == 1);
    CHECK(ed_find(&E, "foo", 0) == 0 && E.anchor.line == 2);
    CHECK(ed_find(&E, "foo", 0) == 0 && E.anchor.line == 0 && E.anchor.col == 0);      /* wrapped */
    CHECK(ed_find(&E, "foo", FIND_BACK) == 0 && E.anchor.line == 2);
    at(0, 0);
    CHECK(ed_find(&E, "foo", FIND_CASE) == 0 && E.anchor.col == 4);
    at(1, 0);
    CHECK(ed_find(&E, "foo", FIND_WORD) == 0 && E.anchor.line == 1);
    CHECK(ed_find(&E, "foo", FIND_WORD) == 0 && E.anchor.line == 0);                   /* not foobar */
    CHECK(ed_find(&E, "zzz", 0) != 0);
}

TEST(replace_and_replace_all) {
    set("a.x = b.x + x;");
    at(0, 0);
    ed_find(&E, "x", FIND_WORD);
    ed_replace(&E, "x", "pos", FIND_WORD);
    CHECK_STR(text(), "a.pos = b.x + x;");
    CHECK_EQ(E.anchor.col, 10);                       /* on to the next */
    CHECK_EQ(ed_replace_all(&E, "x", "pos", FIND_WORD), 2);
    CHECK_STR(text(), "a.pos = b.pos + pos;");
    ed_undo(&E);
    CHECK_STR(text(), "a.pos = b.x + x;");           /* all of them, one step */
}

TEST(paste_is_one_step_and_crlf_round_trips) {
    char dir[] = "/tmp/hxide-edit-XXXXXX";
    REQUIRE(mkdtemp(dir));
    char *f = xprintf("%s/a.sh", dir);
    write_file(f, "one\r\ntwo\r\n", 10);
    chmod(f, 0755);
    ed_free(&E); ed_init(&E);
    REQUIRE(ed_load(&E, f) == 0);
    CHECK(E.crlf);
    CHECK_STR(text(), "one\r\ntwo\r\n");
    at(1, 0);
    ed_paste(&E, "x\r\ny\r\n", 6);
    CHECK_STR(text(), "one\r\nx\r\ny\r\ntwo\r\n");
    REQUIRE(ed_save(&E, f) == 0);
    CHECK(!ed_modified(&E));
    ed_undo(&E); CHECK(ed_modified(&E));
    ed_redo(&E); CHECK(!ed_modified(&E));            /* back where it was saved */
    char *back = read_file(f, NULL);
    CHECK_STR(back, "one\r\nx\r\ny\r\ntwo\r\n");
    free(back);
    struct stat st;
    CHECK(stat(f, &st) == 0 && (st.st_mode & 0777) == 0755);   /* still runnable */
    ed_undo(&E);
    CHECK_STR(text(), "one\r\ntwo\r\n");
    char *c = xprintf("rm -rf %s", dir); if (system(c)) { } free(c); free(f);
}

TEST(replace_spans_is_one_undo_step) {
    editor e;
    ed_init(&e);
    ed_set_text(&e, "int n = n;\nn++;\n", 16);
    epos at[3] = { { 0, 4 }, { 0, 8 }, { 1, 0 } };
    int len[3] = { 1, 1, 1 };
    CHECK_EQ(ed_replace_spans(&e, at, len, 3, "count"), 3);
    char *t = ed_text(&e, NULL);
    CHECK_STR(t, "int count = count;\ncount++;\n");
    free(t);
    CHECK(ed_undo(&e));
    t = ed_text(&e, NULL);
    CHECK_STR(t, "int n = n;\nn++;\n");
    free(t);
    epos past[1] = { { 1, 3 } };                         /* runs off its line: left alone */
    int plen[1] = { 5 };
    CHECK_EQ(ed_replace_spans(&e, past, plen, 1, "x"), 0);
    ed_free(&e);
}
