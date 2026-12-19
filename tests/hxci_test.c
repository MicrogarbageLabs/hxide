// hxci_test.c -- running tests written with hxci's header: what a test's end says
#define _XOPEN_SOURCE 700
#include "hxtest.h"
#include "test.h"
#include "util.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EXITED(code) ((code) << 8)       /* a waitpid status */

static test_case end_of(int wstatus, const char *events) {
    test_case c = { 0 };
    c.file = xstrdup("tests/net.c");
    c.line = 3;
    c.ms = 12;
    hxci_result(&c, wstatus, events);
    return c;
}

static void done(test_case *c) { free(c->name); free(c->file); free(c->status); free(c->message); }

TEST(a_pass_needs_its_end_event) {
    test_case c = end_of(EXITED(0), "{\"ev\":\"end\",\"status\":\"pass\",\"checks\":3,\"failed\":0,\"ms\":1}\n");
    CHECK_STR(c.status, "pass");
    CHECK_STR(c.file, "tests/net.c");
    done(&c);
    c = end_of(EXITED(0), "");                                    /* exit 0 but never said it ended */
    CHECK_STR(c.status, "crash");
    CHECK(strstr(c.message, "not an hxtests binary") != NULL);
    done(&c);
}

TEST(a_failure_is_where_its_first_assert_failed) {
    test_case c = end_of(EXITED(1),
        "{\"ev\":\"note\",\"msg\":\"retrying with IPv4\"}\n"
        "{\"ev\":\"assert\",\"kind\":\"check\",\"file\":\"tests/net.c\",\"line\":11,\"expr\":\"echo(42) == 42\",\"a\":\"41\",\"b\":\"42\",\"msg\":null}\n"
        "{\"ev\":\"assert\",\"kind\":\"require\",\"file\":\"src/net.c\",\"line\":90,\"expr\":\"fd >= 0\",\"a\":null,\"b\":null,\"msg\":null}\n"
        "{\"ev\":\"end\",\"status\":\"fail\",\"checks\":3,\"failed\":2}\n");
    CHECK_STR(c.status, "fail");
    CHECK_STR(c.file, "tests/net.c");
    CHECK_EQ(c.line, 11);
    CHECK_STR(c.message, "check failed: echo(42) == 42 [41 vs 42] (and 1 more); note: retrying with IPv4");
    done(&c);
}

TEST(crashes_timeouts_and_harness_errors) {
    test_case c = end_of(SIGSEGV, "");                            /* killed by a signal */
    CHECK_STR(c.status, "crash");
    CHECK(strstr(c.message, "signal 11") != NULL);
    done(&c);
    c = end_of(-1, "");                                           /* hxide killed it at its timeout */
    CHECK_STR(c.status, "crash");
    CHECK_STR(c.message, "killed after 12 ms, its timeout");
    done(&c);
    c = end_of(EXITED(2), "");
    CHECK_STR(c.status, "crash");
    CHECK(strstr(c.message, "hxtests error") != NULL);
    done(&c);
}

TEST(only_an_include_of_hxtests_counts) {
    char d[] = "/tmp/hxide-hxci-XXXXXX";
    REQUIRE(mkdtemp(d));
    char *a = xprintf("%s/a.c", d), *b = xprintf("%s/b.c", d), *c = xprintf("%s/c.c", d);
    const char *mention = "// not like hxtests.h\nint x;\n", *inc = "  #  include <hxci/hxtests.h>\n", *other = "#include \"myhxtests.h\"\n";
    REQUIRE(write_file(a, mention, strlen(mention)) == 0);
    REQUIRE(write_file(b, inc, strlen(inc)) == 0);
    REQUIRE(write_file(c, other, strlen(other)) == 0);
    strv one = { 0 }, two = { 0 };
    sv_push(&one, a); sv_push(&one, c);
    CHECK(!tests_use_hxci(&one));
    sv_push(&two, a); sv_push(&two, b);
    CHECK(tests_use_hxci(&two));
    sv_free(&one); sv_free(&two);
    remove_tree(d);
    free(a); free(b); free(c);
}

TEST(blocked_tests_count_apart) {
    test_report r = { 0 };
    test_case c = { xstrdup("net/after"), xstrdup("tests/net.c"), xstrdup("blocked"), xstrdup("net/init didn't pass"), 4, 0 };
    test_add(&r, &c);
    CHECK_EQ(r.blocked, 1);
    CHECK_EQ(r.skip, 0);
    char *x = xprintf("/tmp/hxide-junit-%d.xml", (int)getpid());
    REQUIRE(write_junit(x, "net", &r) == 0);
    char *t = read_file(x, NULL);
    REQUIRE(t);
    CHECK(strstr(t, "skipped=\"1\"") != NULL);
    CHECK(strstr(t, "<skipped message=\"net/init didn't pass\"/>") != NULL);
    free(t); remove(x); free(x);
    test_report_free(&r);
}
