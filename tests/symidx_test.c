// symidx_test.c -- the symbol index: what C's file scope defines and declares, and references
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "symidx"
#include "hxtests.h"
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

HXTEST(functions_declared_and_defined) {
    scan("int add(int a, int b);\n"
         "static inline int add(int a, int b) { return a + b; }\n"
         "void (*handler(int sig))(int) { return 0; }\n"
         "int __attribute__((noinline)) slow(void) { int local = 1; return local; }\n");
    HXCHECK_EQ_STR(find("add", 0), "function decl 1:5");
    HXCHECK_EQ_STR(find("add", 1), "function def 2:19");
    HXCHECK_EQ_STR(find("handler", 0), "function def 3:8");
    HXCHECK_EQ_STR(find("slow", 0), "function def 4:31");
    HXCHECK_EQ_INT(count("local"), 0);                      /* inside a body: not file scope */
    HXCHECK_EQ_INT(count("a"), 0);                          /* parameters aren't symbols */
    HXCHECK_EQ_INT(count("noinline"), 0);
}

HXTEST(variables) {
    scan("extern int count;\n"
         "int count = 3, *ptr, table[4] = { 1, 2 };\n"
         "static const struct ops vtab = { .open = 0 };\n"
         "void (*hook)(int) = 0;\n");
    HXCHECK_EQ_STR(find("count", 0), "variable decl 1:12");
    HXCHECK_EQ_STR(find("count", 1), "variable def 2:5");
    HXCHECK_EQ_STR(find("ptr", 0), "variable def 2:17");
    HXCHECK_EQ_STR(find("table", 0), "variable def 2:22");
    HXCHECK_EQ_STR(find("vtab", 0), "variable def 3:25");
    HXCHECK_EQ_INT(count("ops"), 0);                        /* a struct used, not defined */
    HXCHECK_EQ_STR(find("hook", 0), "variable def 4:8");
}

HXTEST(types) {
    scan("struct node;\n"
         "typedef struct node { struct node *next; int v; } node_t, *node_p;\n"
         "typedef enum { RED, GREEN = (1 << 2), BLUE } colour;\n"
         "typedef int (*cmp_fn)(const void *, const void *);\n"
         "union u { int i; float f; };\n"
         "typedef unsigned long ulong;\n");
    HXCHECK_EQ_STR(find("node", 0), "struct decl 1:8");
    HXCHECK_EQ_STR(find("node", 1), "struct def 2:16");
    HXCHECK_EQ_STR(find("node_t", 0), "typedef def 2:51");
    HXCHECK_EQ_STR(find("node_p", 0), "typedef def 2:60");
    HXCHECK_EQ_INT(count("next"), 0);                       /* members aren't */
    HXCHECK_EQ_STR(find("RED", 0), "enumerator def 3:16");
    HXCHECK_EQ_STR(find("GREEN", 0), "enumerator def 3:21");
    HXCHECK_EQ_STR(find("BLUE", 0), "enumerator def 3:39");
    HXCHECK_EQ_STR(find("colour", 0), "typedef def 3:46");
    HXCHECK_EQ_STR(find("cmp_fn", 0), "typedef def 4:15");
    HXCHECK_EQ_STR(find("u", 0), "union def 5:7");
    HXCHECK_EQ_STR(find("ulong", 0), "typedef def 6:23");
}

HXTEST(preprocessor) {
    scan("#include \"hxui.h\"\n"
         "#  include <stdio.h>\n"
         "#define MAX(a, b) \\\n"
         "    ((a) > (b) ? (a) : (b))\n"
         "#define ONE 1\n"
         "#if ONE\n"
         "int after;\n"
         "#endif\n");
    HXCHECK_EQ_STR(find("MAX", 0), "macro def 3:9");
    HXCHECK_EQ_STR(find("ONE", 0), "macro def 5:9");
    HXCHECK_EQ_STR(find("after", 0), "variable def 7:5");  /* the continued #define didn't swallow it */
    HXREQUIRE(x.nfiles == 1);
    HXCHECK_EQ_INT(x.files[0].includes.n, 2);
    HXCHECK_EQ_STR(x.files[0].includes.v[0], "\"hxui.h\"");
    HXCHECK_EQ_STR(x.files[0].includes.v[1], "<stdio.h>");
    char *inc = sx_include_on("  #include \"a/b.h\" // x", 23);
    HXCHECK_EQ_STR(inc, "\"a/b.h\"");
    free(inc);
    HXCHECK(sx_include_on("int x;", 6) == NULL);
}

HXTEST(macros_tests_and_namespaces) {
    scan("HXTEST(adds) { CHECK(1); }\n"             /* a macro's use: no symbol */
         "extern \"C\" {\n"
         "int inside(void);\n"
         "}\n"
         "namespace ns { int f(void) { return 1; } }\n"
         "int Foo::bar(int) { return 2; }\n");
    HXCHECK_EQ_INT(count("HXTEST"), 0);
    HXCHECK_EQ_INT(count("adds"), 0);
    HXCHECK_EQ_STR(find("inside", 0), "function decl 3:5");
    HXCHECK_EQ_STR(find("f", 0), "function def 5:20");
    HXCHECK_EQ_STR(find("bar", 0), "function def 6:10");
}

HXTEST(comments_and_strings_are_not_code) {
    scan("/* int hidden(void) { } */\n"
         "// int also(void);\n"
         "const char *s = \"int nope(void) { }\";\n"
         "char c = '{';\n"
         "int after_all(void);\n");
    HXCHECK_EQ_INT(count("hidden"), 0);
    HXCHECK_EQ_INT(count("also"), 0);
    HXCHECK_EQ_INT(count("nope"), 0);
    HXCHECK_EQ_STR(find("after_all", 0), "function decl 5:5");
}

static char where[256];
static void at(void *ctx, int line, int col) {
    (void)ctx;
    size_t n = strlen(where);
    snprintf(where + n, sizeof where - n, "%d:%d ", line + 1, col + 1);
}

HXTEST(references_are_whole_identifiers_in_code) {
    const char *t = "int n = 1; /* n */\n"
                    "int nn = n + \"n\"[0];\n"
                    "#define TWICE (n * 2)\n";
    where[0] = 0;
    HXCHECK_EQ_INT(sx_refs(t, strlen(t), "n", at, NULL), 3);
    HXCHECK_EQ_STR(where, "1:5 2:10 3:16 ");
}

HXTEST(files_rescanned_dropped_and_swept) {
    sx_free(&x);
    sx_set_text(&x, "a.c", "int a1;\n", 8);
    sx_set_text(&x, "b.c", "int b1;\n", 8);
    sx_set_text(&x, "a.c", "int a2;\n", 8);            /* again: a1 is gone */
    HXCHECK_EQ_INT(count("a1"), 0);
    HXCHECK_EQ_INT(count("a2"), 1);
    sx_drop(&x, "a.c");
    HXCHECK_EQ_INT(count("a2"), 0);
    HXCHECK_EQ_STR(find("b1", 0), "variable def 1:5");
    HXCHECK_EQ_INT(sx_file(&x, "b.c"), 0);                   /* moved into the dropped one's place */
    sx_unsee(&x);
    sx_sweep(&x);
    HXCHECK_EQ_INT(x.nfiles, 0);
    HXCHECK_EQ_INT(x.nsyms, 0);
    sx_free(&x);
}

HXTESTS_MAIN()
