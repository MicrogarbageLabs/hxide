// hilite_test.c -- the C/C++ and Rust lexers, a line at a time
#include "hxtest.h"
#include "hilite.h"

#include <string.h>

/* the kinds as letters: . text, k keyword, t type, s string, n number, c comment, p preprocessor */
static char out[256];
static int lang = LANG_C;
static int run(int in, const char *s) {
    unsigned char k[256];
    int n = (int)strlen(s);
    int st = hl_line(lang, in, s, n, k);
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

static int rs(int in, const char *s) { lang = LANG_RUST; int st = run(in, s); lang = LANG_C; return st; }

TEST(rust) {
    CHECK_EQ(hl_lang("src/main.rs"), LANG_RUST);
    rs(0, "pub fn area(&self) -> f64 {");
    CHECK_STR(out, "kkk.kk.......kkkk.....ttt..");
    rs(0, "let v: Vec<String> = vec![1_000u32, 0xFF];");
    CHECK_STR(out, "kkk....ttt.tttttt....pppp.nnnnnnnn..nnnn..");
    rs(0, "#[derive(Debug)] struct P<'a> { s: &'a str, c: '\\n' }");
    CHECK_STR(out, "pppppppppppppppp.kkkkkk.t.tt........tt.ttt.....ssss..");
    rs(0, "for i in 0..10 { x += 1.5e3; }");
    CHECK_STR(out, "kkk...kk.n..nn........nnnnn...");
    rs(0, "let r = r#\"a \"q\" b\"#; // done");
    CHECK_STR(out, "kkk.....ssssssssssss..ccccccc");
    CHECK_EQ(rs(0, "let s = \"two"), 3);                /* a string can go on to the next line */
    CHECK_EQ(rs(3, "lines\"; let x = 1;"), 0);
    CHECK_STR(out, "ssssss..kkk.....n.");
    CHECK_EQ(rs(0, "/* a"), 1);
    CHECK_EQ(rs(1, "b */ fn"), 0);
    CHECK_STR(out, "cccc.kk");
}
