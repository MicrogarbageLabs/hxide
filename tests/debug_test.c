// debug_test.c -- a debugging session with the real lldb-dap, on a small program built here
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "debug"
#include "hxtests.h"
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
        HXREQUIRE(cond); \
    } while (0)

#define SETTLED(d) ((d)->state == DBG_STOPPED && !dbg_busy(d))

static dnode *kid(dnode *n, const char *name) {
    for (int i = 0; n && i < n->nkids; i++) if (!strcmp(n->kids[i]->name, name)) return n->kids[i];
    return NULL;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN                /* windows.h would include rpc.h, and find ours */
#include <windows.h>
static int under_wine(void) { HMODULE nt = GetModuleHandleA("ntdll.dll"); return nt && GetProcAddress(nt, "wine_get_version"); }
#endif

HXTEST(debugs_a_program) {
#ifdef _WIN32
    if (under_wine()) hxtests_skip("lldb can't stop a program under wine: this one runs on Windows itself");
#endif
    char *adapter = dbg_find_adapter();
    if (!adapter) hxtests_skip("no lldb-dap");
    if (!find_in_path("clang")) { free(adapter); hxtests_skip("no clang"); }
    char *dir = px_tmpdir("hxide-dbg");
    HXREQUIRE(dir);
#ifdef _WIN32
    char *src = xprintf("%s/t.c", dir), *exe = xprintf("%s/t.exe", dir);
#else
    char *src = xprintf("%s/t.c", dir), *exe = xprintf("%s/t", dir);
#endif
    HXREQUIRE(write_file(src, SRC, strlen(SRC)) == 0);
    char *cc = NULL;
    const char *ccv[] = { "clang", "-g", "-O0", "-o", exe, src, NULL };
    px_proc cp;
    int st = 1;
    HXREQUIRE(px_spawn(&cp, ccv, NULL) == 0 && px_wait(&cp, &st) == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    dbg d;
    dbg_init(&d, notify, NULL);
    dbg_bp_toggle(&d, src, 4);
    dbg_watch_add(&d, "*n + 100");
    dbg_watch_add(&d, "(int)((char *)getenv(\"HX_DBG\"))[0]");   /* env = reaches the program: 'y' */
    strv args = { 0 }, env = { 0 };
    sv_push(&args, "hello world");
    sv_push(&env, "HX_DBG=yes");
    char err[256];
    HXREQUIRE(dbg_start(&d, adapter, exe, &args, &env, NULL, dir, NULL, NULL, NULL, err, sizeof err) == 0);

    /* stopped in bump, called from main */
    WAIT(&d, SETTLED(&d) && d.nframes >= 2 && d.frames[0]->nkids);
    HXCHECK(d.bps[0].verified);
    HXCHECK_EQ_STR(d.frames[0]->name, "bump");
    HXCHECK_EQ_INT(d.frames[0]->line, 4);
    HXCHECK_EQ_STR(d.frames[0]->path, src);
    HXCHECK_EQ_STR(d.frames[1]->name, "main");
    HXCHECK_EQ_INT(d.frames[1]->line, 11);
    HXCHECK(d.frames[0]->open && !d.frames[1]->open);          /* the top one is open */
    HXCHECK(kid(d.frames[0], "n") && kid(d.frames[0], "p"));
    HXCHECK_EQ_STR(d.watches[0]->value, "100");
    HXCHECK_EQ_STR(d.watches[1]->value, "121");

    /* open main, and what p points at */
    dbg_toggle(&d, d.frames[1]);
    dbg_toggle(&d, kid(d.frames[0], "p"));
    WAIT(&d, SETTLED(&d));
    HXCHECK_EQ_STR(kid(d.frames[1], "count") ? kid(d.frames[1], "count")->value : "", "0");
    HXCHECK_EQ_STR(kid(kid(d.frames[0], "p"), "x") ? kid(kid(d.frames[0], "p"), "x")->value : "", "1");
    char *main_key = xstrdup(d.frames[1]->key);

    /* a step: what the pointer changed shows in the caller, marked */
    dbg_next(&d);
    WAIT(&d, SETTLED(&d) && d.nframes && d.frames[0]->line == 5 && d.nframes > 1 && d.frames[1]->nkids);
    HXCHECK_EQ_STR(d.frames[1]->key, main_key);                    /* main is still main */
    HXCHECK(d.frames[1]->open);                                 /* and still open */
    dnode *count = kid(d.frames[1], "count");
    HXREQUIRE(count);
    HXCHECK_EQ_STR(count->value, "1");
    HXCHECK(count->changed);
    HXCHECK(!kid(d.frames[1], "i")->changed);
    HXCHECK_EQ_STR(d.watches[0]->value, "101");
    HXCHECK(d.watches[0]->changed);

    dbg_next(&d);                                             /* p->x += 10, seen through p */
    WAIT(&d, SETTLED(&d) && d.nframes && d.frames[0]->line == 6 && kid(kid(d.frames[0], "p"), "x"));
    dnode *x = kid(kid(d.frames[0], "p"), "x");
    HXCHECK_EQ_STR(x->value, "11");
    HXCHECK(x->changed);
    HXCHECK(!d.watches[0]->changed);

    /* a watch in another frame */
    dbg_watch_add(&d, "where.x * 2");
    WAIT(&d, SETTLED(&d));
    HXCHECK(strstr(d.watches[2]->value, "where") != NULL || strstr(d.watches[2]->value, "error") != NULL);   /* not in bump */
    dbg_select(&d, 1);
    WAIT(&d, SETTLED(&d));
    HXCHECK_EQ_STR(d.watches[2]->value, "22");

    /* off the breakpoint, and on to the end */
    dbg_bp_toggle(&d, src, 4);
    HXCHECK_EQ_INT(d.nbps, 0);
    dbg_continue(&d);
    WAIT(&d, d.state == DBG_OFF);
    HXCHECK_EQ_INT(d.exit_code, 7);
    HXCHECK(out.s && strstr(out.s, "count 3 hello world"));
    HXCHECK_EQ_STR(d.watches[0]->value, "");                       /* nothing to evaluate in */
    HXCHECK(states >= 3);

    dbg_free(&d);
    sv_free(&args); sv_free(&env);
    free(main_key);
    buf_free(&out);
    char *rm = NULL;
    HXCHECK(remove_tree(dir) == 0); free(dir);
    free(rm); free(cc); free(src); free(exe); free(adapter);
}

HXTEST(an_adapter_that_is_not_there) {
    dbg d;
    dbg_init(&d, notify, NULL);
    char err[256];
    HXCHECK(dbg_start(&d, "no-such-debug-adapter", "/bin/true", NULL, NULL, NULL, "/tmp", NULL, NULL, NULL, err, sizeof err) != 0);
    HXCHECK(strstr(err, "can't start no-such-debug-adapter") != NULL);   /* said at once: it isn't there */
    HXCHECK(d.state == DBG_OFF);
    dbg_free(&d);
}

HXTEST(breakpoints_without_a_session) {
    dbg d;
    dbg_init(&d, NULL, NULL);
    dbg_bp_toggle(&d, "/a.c", 3);
    dbg_bp_toggle(&d, "/b.c", 3);
    dbg_bp_toggle(&d, "/a.c", 9);
    HXCHECK_EQ_INT(dbg_bp_find(&d, "/a.c", 9), 2);
    dbg_bp_toggle(&d, "/a.c", 3);
    HXCHECK_EQ_INT(d.nbps, 2);
    HXCHECK_EQ_INT(dbg_bp_find(&d, "/a.c", 3), -1);
    HXCHECK_EQ_INT(dbg_bp_find(&d, "/a.c", 9), 1);
    /* lines added above move them; lines taken out pull them up */
    dbg_bp_toggle(&d, "/a.c", 20);
    dbg_bp_shift(&d, "/a.c", 5, 2);                           /* two lines after line 5 */
    HXCHECK(dbg_bp_find(&d, "/a.c", 11) >= 0);
    HXCHECK(dbg_bp_find(&d, "/a.c", 22) >= 0);
    HXCHECK(dbg_bp_find(&d, "/b.c", 3) >= 0);                   /* another file: as it was */
    dbg_bp_shift(&d, "/a.c", 10, -1);                         /* line 11 joined line 10 */
    HXCHECK(dbg_bp_find(&d, "/a.c", 10) >= 0);
    HXCHECK(dbg_bp_find(&d, "/a.c", 21) >= 0);
    dbg_bp_toggle(&d, "/a.c", 9);
    dbg_bp_shift(&d, "/a.c", 8, -5);                          /* 9..13 went: 9 and 10 land on 8, as one */
    HXCHECK(dbg_bp_find(&d, "/a.c", 8) >= 0);
    HXCHECK_EQ_INT(d.nbps, 3);
    dbg_watch_add(&d, "x");
    dbg_watch_add(&d, "x");                                   /* once */
    HXCHECK_EQ_INT(d.nwatches, 1);
    dbg_watch_remove(&d, 0);
    HXCHECK_EQ_INT(d.nwatches, 0);
    dbg_bp_clear(&d);
    HXCHECK_EQ_INT(d.nbps, 0);
    dbg_free(&d);
}

HXTESTS_MAIN()
