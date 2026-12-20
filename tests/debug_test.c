// debug_test.c -- a debugging session with the real lldb-dap, on a small program built here
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "hxtest.h"
#include "debug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *SRC =
    "#include <stdio.h>\n"                          /* 1 */
    "struct pt { int x, y; };\n"                    /* 2 */
    "static void bump(int *n, struct pt *p) {\n"    /* 3 */
    "    *n += 1;\n"                                /* 4 */
    "    p->x += 10;\n"                             /* 5 */
    "}\n"                                           /* 6 */
    "int main(int argc, char **argv) {\n"           /* 7 */
    "    int count = 0;\n"                          /* 8 */
    "    struct pt where = { 1, 2 };\n"             /* 9 */
    "    for (int i = 0; i < 3; i++) {\n"           /* 10 */
    "        bump(&count, &where);\n"               /* 11 */
    "        printf(\"count %d %s\\n\", count, argc > 1 ? argv[1] : \"-\");\n"   /* 12 */
    "    }\n"
    "    return 7;\n"
    "}\n";

static buf out;
static int states;
static void notify(void *ctx, int what, const char *text) {
    (void)ctx;
    if (what == DBG_N_OUTPUT && text) buf_adds(&out, text);
    if (what == DBG_N_STATE) states++;
}

/* pump until cond holds: up to 15 s */
#define WAIT(d, cond) do { \
        for (int w_ = 0; w_ < 1500 && !(cond); w_++) { dbg_pump(d); if (cond) break; struct timespec t_ = { 0, 10000000 }; nanosleep(&t_, NULL); } \
        REQUIRE(cond); \
    } while (0)

#define SETTLED(d) ((d)->state == DBG_STOPPED && !dbg_busy(d))

static dnode *kid(dnode *n, const char *name) {
    for (int i = 0; n && i < n->nkids; i++) if (!strcmp(n->kids[i]->name, name)) return n->kids[i];
    return NULL;
}

TEST(debugs_a_program) {
    char *adapter = dbg_find_adapter();
    if (!adapter) SKIP("no lldb-dap");
    if (!find_in_path("clang")) { free(adapter); SKIP("no clang"); }
    char dir[] = "/tmp/hxide-dbg-XXXXXX";
    REQUIRE(mkdtemp(dir));
    char *src = xprintf("%s/t.c", dir), *exe = xprintf("%s/t", dir);
    REQUIRE(write_file(src, SRC, strlen(SRC)) == 0);
    char *cc = xprintf("clang -g -O0 -o '%s' '%s'", exe, src);
    REQUIRE(system(cc) == 0);

    dbg d;
    dbg_init(&d, notify, NULL);
    dbg_bp_toggle(&d, src, 4);
    dbg_watch_add(&d, "*n + 100");
    dbg_watch_add(&d, "(int)((char *)getenv(\"HX_DBG\"))[0]");   /* env = reaches the program: 'y' */
    strv args = { 0 }, env = { 0 };
    sv_push(&args, "hello world");
    sv_push(&env, "HX_DBG=yes");
    char err[256];
    REQUIRE(dbg_start(&d, adapter, exe, &args, &env, NULL, dir, NULL, NULL, NULL, err, sizeof err) == 0);

    /* stopped in bump, called from main */
    WAIT(&d, SETTLED(&d) && d.nframes >= 2 && d.frames[0]->nkids);
    CHECK(d.bps[0].verified);
    CHECK_STR(d.frames[0]->name, "bump");
    CHECK_EQ(d.frames[0]->line, 4);
    CHECK_STR(d.frames[0]->path, src);
    CHECK_STR(d.frames[1]->name, "main");
    CHECK_EQ(d.frames[1]->line, 11);
    CHECK(d.frames[0]->open && !d.frames[1]->open);          /* the top one is open */
    CHECK(kid(d.frames[0], "n") && kid(d.frames[0], "p"));
    CHECK_STR(d.watches[0]->value, "100");
    CHECK_STR(d.watches[1]->value, "121");

    /* open main, and what p points at */
    dbg_toggle(&d, d.frames[1]);
    dbg_toggle(&d, kid(d.frames[0], "p"));
    WAIT(&d, SETTLED(&d));
    CHECK_STR(kid(d.frames[1], "count") ? kid(d.frames[1], "count")->value : "", "0");
    CHECK_STR(kid(kid(d.frames[0], "p"), "x") ? kid(kid(d.frames[0], "p"), "x")->value : "", "1");
    char *main_key = xstrdup(d.frames[1]->key);

    /* a step: what the pointer changed shows in the caller, marked */
    dbg_next(&d);
    WAIT(&d, SETTLED(&d) && d.nframes && d.frames[0]->line == 5 && d.nframes > 1 && d.frames[1]->nkids);
    CHECK_STR(d.frames[1]->key, main_key);                    /* main is still main */
    CHECK(d.frames[1]->open);                                 /* and still open */
    dnode *count = kid(d.frames[1], "count");
    REQUIRE(count);
    CHECK_STR(count->value, "1");
    CHECK(count->changed);
    CHECK(!kid(d.frames[1], "i")->changed);
    CHECK_STR(d.watches[0]->value, "101");
    CHECK(d.watches[0]->changed);

    dbg_next(&d);                                             /* p->x += 10, seen through p */
    WAIT(&d, SETTLED(&d) && d.nframes && d.frames[0]->line == 6 && kid(kid(d.frames[0], "p"), "x"));
    dnode *x = kid(kid(d.frames[0], "p"), "x");
    CHECK_STR(x->value, "11");
    CHECK(x->changed);
    CHECK(!d.watches[0]->changed);

    /* a watch in another frame */
    dbg_watch_add(&d, "where.x * 2");
    WAIT(&d, SETTLED(&d));
    CHECK(strstr(d.watches[2]->value, "where") != NULL || strstr(d.watches[2]->value, "error") != NULL);   /* not in bump */
    dbg_select(&d, 1);
    WAIT(&d, SETTLED(&d));
    CHECK_STR(d.watches[2]->value, "22");

    /* off the breakpoint, and on to the end */
    dbg_bp_toggle(&d, src, 4);
    CHECK_EQ(d.nbps, 0);
    dbg_continue(&d);
    WAIT(&d, d.state == DBG_OFF);
    CHECK_EQ(d.exit_code, 7);
    CHECK(out.s && strstr(out.s, "count 3 hello world"));
    CHECK_STR(d.watches[0]->value, "");                       /* nothing to evaluate in */
    CHECK(states >= 3);

    dbg_free(&d);
    sv_free(&args); sv_free(&env);
    free(main_key);
    buf_free(&out);
    char *rm = xprintf("rm -rf '%s'", dir);
    CHECK(system(rm) == 0);
    free(rm); free(cc); free(src); free(exe); free(adapter);
}

TEST(an_adapter_that_is_not_there) {
    dbg d;
    dbg_init(&d, notify, NULL);
    char err[256];
    REQUIRE(dbg_start(&d, "no-such-debug-adapter", "/bin/true", NULL, NULL, NULL, "/tmp", NULL, NULL, NULL, err, sizeof err) == 0);
    WAIT(&d, d.state == DBG_OFF);
    dbg_free(&d);
}

TEST(breakpoints_without_a_session) {
    dbg d;
    dbg_init(&d, NULL, NULL);
    dbg_bp_toggle(&d, "/a.c", 3);
    dbg_bp_toggle(&d, "/b.c", 3);
    dbg_bp_toggle(&d, "/a.c", 9);
    CHECK_EQ(dbg_bp_find(&d, "/a.c", 9), 2);
    dbg_bp_toggle(&d, "/a.c", 3);
    CHECK_EQ(d.nbps, 2);
    CHECK_EQ(dbg_bp_find(&d, "/a.c", 3), -1);
    CHECK_EQ(dbg_bp_find(&d, "/a.c", 9), 1);
    /* lines added above move them; lines taken out pull them up */
    dbg_bp_toggle(&d, "/a.c", 20);
    dbg_bp_shift(&d, "/a.c", 5, 2);                           /* two lines after line 5 */
    CHECK(dbg_bp_find(&d, "/a.c", 11) >= 0);
    CHECK(dbg_bp_find(&d, "/a.c", 22) >= 0);
    CHECK(dbg_bp_find(&d, "/b.c", 3) >= 0);                   /* another file: as it was */
    dbg_bp_shift(&d, "/a.c", 10, -1);                         /* line 11 joined line 10 */
    CHECK(dbg_bp_find(&d, "/a.c", 10) >= 0);
    CHECK(dbg_bp_find(&d, "/a.c", 21) >= 0);
    dbg_bp_toggle(&d, "/a.c", 9);
    dbg_bp_shift(&d, "/a.c", 8, -5);                          /* 9..13 went: 9 and 10 land on 8, as one */
    CHECK(dbg_bp_find(&d, "/a.c", 8) >= 0);
    CHECK_EQ(d.nbps, 3);
    dbg_watch_add(&d, "x");
    dbg_watch_add(&d, "x");                                   /* once */
    CHECK_EQ(d.nwatches, 1);
    dbg_watch_remove(&d, 0);
    CHECK_EQ(d.nwatches, 0);
    dbg_bp_clear(&d);
    CHECK_EQ(d.nbps, 0);
    dbg_free(&d);
}
