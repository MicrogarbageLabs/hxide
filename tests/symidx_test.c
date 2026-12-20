// symidx_test.c -- the symbol index: what C's file scope defines and declares, and references
#include "hxtest.h"
#include "symidx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static symidx x;

static void scan(const char *text) {
    sx_free(&x);
    sx_set_text(&x, "a.c", text, strlen(text));
}

/* "kind def line:col" of the n-th symbol called name, or "" */
static char got[64];
static const char *find(const char *name, int nth) {
    int idx[16];
    int n = sx_lookup(&x, name, idx, 16);
    if (nth >= n) return "";
    const sym *s = &x.syms[idx[nth]];
    snprintf(got, sizeof got, "%s %s %d:%d", sx_kind_name(s->kind), s->def ? "def" : "decl", s->line + 1, s->col + 1);
    return got;
}

static int count(const char *name) { int idx[1]; return sx_lookup(&x, name, idx, 0); }

TEST(functions_declared_and_defined) {
    scan("int add(int a, int b);\n"
         "static inline int add(int a, int b) { return a + b; }\n"
         "void (*handler(int sig))(int) { return 0; }\n"
         "int __attribute__((noinline)) slow(void) { int local = 1; return local; }\n");
    CHECK_STR(find("add", 0), "function decl 1:5");
    CHECK_STR(find("add", 1), "function def 2:19");
    CHECK_STR(find("handler", 0), "function def 3:8");
    CHECK_STR(find("slow", 0), "function def 4:31");
    CHECK_EQ(count("local"), 0);                      /* inside a body: not file scope */
    CHECK_EQ(count("a"), 0);                          /* parameters aren't symbols */
    CHECK_EQ(count("noinline"), 0);
}

TEST(variables) {
    scan("extern int count;\n"
         "int count = 3, *ptr, table[4] = { 1, 2 };\n"
         "static const struct ops vtab = { .open = 0 };\n"
         "void (*hook)(int) = 0;\n");
    CHECK_STR(find("count", 0), "variable decl 1:12");
    CHECK_STR(find("count", 1), "variable def 2:5");
    CHECK_STR(find("ptr", 0), "variable def 2:17");
    CHECK_STR(find("table", 0), "variable def 2:22");
    CHECK_STR(find("vtab", 0), "variable def 3:25");
    CHECK_EQ(count("ops"), 0);                        /* a struct used, not defined */
    CHECK_STR(find("hook", 0), "variable def 4:8");
}

TEST(types) {
    scan("struct node;\n"
         "typedef struct node { struct node *next; int v; } node_t, *node_p;\n"
         "typedef enum { RED, GREEN = (1 << 2), BLUE } colour;\n"
         "typedef int (*cmp_fn)(const void *, const void *);\n"
         "union u { int i; float f; };\n"
         "typedef unsigned long ulong;\n");
    CHECK_STR(find("node", 0), "struct decl 1:8");
    CHECK_STR(find("node", 1), "struct def 2:16");
    CHECK_STR(find("node_t", 0), "typedef def 2:51");
    CHECK_STR(find("node_p", 0), "typedef def 2:60");
    CHECK_EQ(count("next"), 0);                       /* members aren't */
    CHECK_STR(find("RED", 0), "enumerator def 3:16");
    CHECK_STR(find("GREEN", 0), "enumerator def 3:21");
    CHECK_STR(find("BLUE", 0), "enumerator def 3:39");
    CHECK_STR(find("colour", 0), "typedef def 3:46");
    CHECK_STR(find("cmp_fn", 0), "typedef def 4:15");
    CHECK_STR(find("u", 0), "union def 5:7");
    CHECK_STR(find("ulong", 0), "typedef def 6:23");
}

TEST(preprocessor) {
    scan("#include \"hxui.h\"\n"
         "#  include <stdio.h>\n"
         "#define MAX(a, b) \\\n"
         "    ((a) > (b) ? (a) : (b))\n"
         "#define ONE 1\n"
         "#if ONE\n"
         "int after;\n"
         "#endif\n");
    CHECK_STR(find("MAX", 0), "macro def 3:9");
    CHECK_STR(find("ONE", 0), "macro def 5:9");
    CHECK_STR(find("after", 0), "variable def 7:5");  /* the continued #define didn't swallow it */
    REQUIRE(x.nfiles == 1);
    CHECK_EQ(x.files[0].includes.n, 2);
    CHECK_STR(x.files[0].includes.v[0], "\"hxui.h\"");
    CHECK_STR(x.files[0].includes.v[1], "<stdio.h>");
    char *inc = sx_include_on("  #include \"a/b.h\" // x", 23);
    CHECK_STR(inc, "\"a/b.h\"");
    free(inc);
    CHECK(sx_include_on("int x;", 6) == NULL);
}

TEST(macros_tests_and_namespaces) {
    scan("HXTEST(adds) { CHECK(1); }\n"             /* a macro's use: no symbol */
         "extern \"C\" {\n"
         "int inside(void);\n"
         "}\n"
         "namespace ns { int f(void) { return 1; } }\n"
         "int Foo::bar(int) { return 2; }\n");
    CHECK_EQ(count("HXTEST"), 0);
    CHECK_EQ(count("adds"), 0);
    CHECK_STR(find("inside", 0), "function decl 3:5");
    CHECK_STR(find("f", 0), "function def 5:20");
    CHECK_STR(find("bar", 0), "function def 6:10");
}

TEST(comments_and_strings_are_not_code) {
    scan("/* int hidden(void) { } */\n"
         "// int also(void);\n"
         "const char *s = \"int nope(void) { }\";\n"
         "char c = '{';\n"
         "int after_all(void);\n");
    CHECK_EQ(count("hidden"), 0);
    CHECK_EQ(count("also"), 0);
    CHECK_EQ(count("nope"), 0);
    CHECK_STR(find("after_all", 0), "function decl 5:5");
}

static char where[256];
static void at(void *ctx, int line, int col) {
    (void)ctx;
    size_t n = strlen(where);
    snprintf(where + n, sizeof where - n, "%d:%d ", line + 1, col + 1);
}

TEST(references_are_whole_identifiers_in_code) {
    const char *t = "int n = 1; /* n */\n"
                    "int nn = n + \"n\"[0];\n"
                    "#define TWICE (n * 2)\n";
    where[0] = 0;
    CHECK_EQ(sx_refs(t, strlen(t), "n", at, NULL), 3);
    CHECK_STR(where, "1:5 2:10 3:16 ");
}

TEST(files_rescanned_dropped_and_swept) {
    sx_free(&x);
    sx_set_text(&x, "a.c", "int a1;\n", 8);
    sx_set_text(&x, "b.c", "int b1;\n", 8);
    sx_set_text(&x, "a.c", "int a2;\n", 8);            /* again: a1 is gone */
    CHECK_EQ(count("a1"), 0);
    CHECK_EQ(count("a2"), 1);
    sx_drop(&x, "a.c");
    CHECK_EQ(count("a2"), 0);
    CHECK_STR(find("b1", 0), "variable def 1:5");
    CHECK_EQ(sx_file(&x, "b.c"), 0);                   /* moved into the dropped one's place */
    sx_unsee(&x);
    sx_sweep(&x);
    CHECK_EQ(x.nfiles, 0);
    CHECK_EQ(x.nsyms, 0);
    sx_free(&x);
}
