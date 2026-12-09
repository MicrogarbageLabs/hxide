// hilite_test.c -- the C/C++ lexer, a line at a time
#include "hxtest.h"
#include "hilite.h"

#include <string.h>

/* the kinds as letters: . text, k keyword, t type, s string, n number, c comment, p preprocessor */
static char out[256];
static int run(int in, const char *s) {
    unsigned char k[256];
    int n = (int)strlen(s);
    int st = hl_line(LANG_C, in, s, n, k);
    for (int i = 0; i < n; i++) out[i] = ".ktsncp"[k[i]];
    out[n] = 0;
    return st;
}

TEST(keywords_types_numbers_strings) {
    run(0, "static int x = 0x1F + 'a';");
    CHECK_STR(out, "kkkkkk.ttt.....nnnn...sss.");
    run(0, "uint8_t v = 1.5e-3f; // done");
    CHECK_STR(out, "ttttttt.....nnnnnnn..ccccccc");
    run(0, "char *s = \"a \\\"q\\\" b\";");
    CHECK_STR(out, "tttt......sssssssssss.");
    run(0, "x2 = y1;");                                 /* digits inside names aren't numbers */
    CHECK_STR(out, "........");
}

TEST(preprocessor) {
    run(0, "#include <stdio.h>");
    CHECK_STR(out, "pppppppp.sssssssss");
    run(0, "  # if defined(X) && Y");
    CHECK_STR(out, "..pppp.ppppppp........");
    CHECK_EQ(run(0, "#define M(a) \\"), 2);           /* continued */
    CHECK_EQ(run(2, "    (a + 1)"), 0);
}

TEST(block_comments_span_lines) {
    CHECK_EQ(run(0, "int a; /* starts"), 1);
    CHECK_STR(out, "ttt....ccccccccc");
    CHECK_EQ(run(1, "still inside"), 1);
    CHECK_STR(out, "cccccccccccc");
    CHECK_EQ(run(1, "ends */ return 1;"), 0);
    CHECK_STR(out, "ccccccc.kkkkkk.n.");
    CHECK_EQ(run(0, "a /* b */ c"), 0);
    CHECK_STR(out, "..ccccccc..");
}

TEST(languages_by_extension) {
    CHECK_EQ(hl_lang("src/a.c"), LANG_C);
    CHECK_EQ(hl_lang("x.hpp"), LANG_C);
    CHECK_EQ(hl_lang("README.md"), LANG_NONE);
    unsigned char k[4];
    CHECK_EQ(hl_line(LANG_NONE, 0, "int", 3, k), 0);
    CHECK(k[0] == HL_TEXT && k[2] == HL_TEXT);
}
