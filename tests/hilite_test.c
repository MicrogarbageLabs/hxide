// hilite_test.c -- the C/C++ and Rust lexers, a line at a time
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "hilite"
#include "hxtests.h"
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

HXTEST(keywords_types_numbers_strings) {
    run(0, "static int x = 0x1F + 'a';");
    HXCHECK_EQ_STR(out, "kkkkkk.ttt.....nnnn...sss.");
    run(0, "uint8_t v = 1.5e-3f; // done");
    HXCHECK_EQ_STR(out, "ttttttt.....nnnnnnn..ccccccc");
    run(0, "char *s = \"a \\\"q\\\" b\";");
    HXCHECK_EQ_STR(out, "tttt......sssssssssss.");
    run(0, "x2 = y1;");                                 /* digits inside names aren't numbers */
    HXCHECK_EQ_STR(out, "........");
}

HXTEST(preprocessor) {
    run(0, "#include <stdio.h>");
    HXCHECK_EQ_STR(out, "pppppppp.sssssssss");
    run(0, "  # if defined(X) && Y");
    HXCHECK_EQ_STR(out, "..pppp.ppppppp........");
    HXCHECK_EQ_INT(run(0, "#define M(a) \\"), 2);           /* continued */
    HXCHECK_EQ_INT(run(2, "    (a + 1)"), 0);
}

HXTEST(block_comments_span_lines) {
    HXCHECK_EQ_INT(run(0, "int a; /* starts"), 1);
    HXCHECK_EQ_STR(out, "ttt....ccccccccc");
    HXCHECK_EQ_INT(run(1, "still inside"), 1);
    HXCHECK_EQ_STR(out, "cccccccccccc");
    HXCHECK_EQ_INT(run(1, "ends */ return 1;"), 0);
    HXCHECK_EQ_STR(out, "ccccccc.kkkkkk.n.");
    HXCHECK_EQ_INT(run(0, "a /* b */ c"), 0);
    HXCHECK_EQ_STR(out, "..ccccccc..");
}

HXTEST(languages_by_extension) {
    HXCHECK_EQ_INT(hl_lang("src/a.c"), LANG_C);
    HXCHECK_EQ_INT(hl_lang("x.hpp"), LANG_C);
    HXCHECK_EQ_INT(hl_lang("README.md"), LANG_NONE);
    unsigned char k[4];
    HXCHECK_EQ_INT(hl_line(LANG_NONE, 0, "int", 3, k), 0);
    HXCHECK(k[0] == HL_TEXT && k[2] == HL_TEXT);
}

static int rs(int in, const char *s) { lang = LANG_RUST; int st = run(in, s); lang = LANG_C; return st; }

HXTEST(rust) {
    HXCHECK_EQ_INT(hl_lang("src/main.rs"), LANG_RUST);
    rs(0, "pub fn area(&self) -> f64 {");
    HXCHECK_EQ_STR(out, "kkk.kk.......kkkk.....ttt..");
    rs(0, "let v: Vec<String> = vec![1_000u32, 0xFF];");
    HXCHECK_EQ_STR(out, "kkk....ttt.tttttt....pppp.nnnnnnnn..nnnn..");
    rs(0, "#[derive(Debug)] struct P<'a> { s: &'a str, c: '\\n' }");
    HXCHECK_EQ_STR(out, "pppppppppppppppp.kkkkkk.t.tt........tt.ttt.....ssss..");
    rs(0, "for i in 0..10 { x += 1.5e3; }");
    HXCHECK_EQ_STR(out, "kkk...kk.n..nn........nnnnn...");
    rs(0, "let r = r#\"a \"q\" b\"#; // done");
    HXCHECK_EQ_STR(out, "kkk.....ssssssssssss..ccccccc");
    HXCHECK_EQ_INT(rs(0, "let s = \"two"), 3);                /* a string can go on to the next line */
    HXCHECK_EQ_INT(rs(3, "lines\"; let x = 1;"), 0);
    HXCHECK_EQ_STR(out, "ssssss..kkk.....n.");
    HXCHECK_EQ_INT(rs(0, "/* a"), 1);
    HXCHECK_EQ_INT(rs(1, "b */ fn"), 0);
    HXCHECK_EQ_STR(out, "cccc.kk");
}

HXTESTS_MAIN()
