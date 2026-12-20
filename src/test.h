/* test.h -- running the test binary and reporting what it found. */
#ifndef HXIDE_TEST_H
#define HXIDE_TEST_H

#include "proj.h"

typedef struct {
    char  *name, *file, *status, *message;   /* status: pass, fail, crash, skip, blocked */
    int    line;
    double ms;
} test_case;

typedef struct { test_case *v; int n, cap; int pass, fail, crash, skip, blocked; } test_report;

/* Runs bin from the project root (the current directory) with filter (may be
   NULL), collecting results from HXTEST_OUT. Returns 0 if nothing failed or
   crashed, 1 if something did, -1 if it couldn't run. */
int  run_tests(const char *bin, const char *config, const char *filter, test_report *r);
/* hxci's tests (github.com/MicrogarbageLabs/hxci): test files that include
   hxtests.h bring their own main, and the binary speaks hxci's protocol. It's
   run the way hxci runs it: its tests listed (--hxci-list), then each selected
   test and what it depends on, in order, alone in a process (--hxci-run) with
   its timeout. A test whose dependency failed is blocked, not run. Each test's
   files go under build/<dir>/hxci/<suite>/<name>/ (out/, the directory
   dependents read, log.txt and events.jsonl). A line is printed a test, with
   where each assert failed under it, and a failure's place is where its first
   assert failed. Returns as run_tests. */
int  tests_use_hxci(const strv *files);
int  hxtests_has_main(const char *file);   /* a line starting HXTESTS_MAIN( */
/* every binary's tests, as one set: a test may depend on one in another binary. Each binary has its
   own build/<dir>/ (its tests' files go in build/<dir>/hxci/) and env = (may be NULL). */
typedef struct { const char *path, *dir; const strv *env; } hxbin;
int  run_hxtests(const hxbin *bins, int nbins, const char *filter, test_report *r);
/* One test's end, from how its process ended (a waitpid status, or -1 for
   "timed out") and its events file's text (may be NULL); fills c's status,
   message, and file and line if an assert failed. Exposed for tests. */
void hxci_result(test_case *c, int wstatus, const char *events);

/* What runs Windows (.exe) test programs: wine (its command), or NULL. Under wine each timeout gets 5 s
   more for wine to start, and WINEDEBUG=-all quiets it unless it's set. */
void tests_run_with(const char *wine);

int  write_junit(const char *path, const char *suite, const test_report *r);
int  read_results(const char *jsonl, test_report *r);   /* for tests and the IDE */
void test_add(test_report *r, const test_case *c);      /* takes c's strings; counts it */
void test_report_free(test_report *r);

#endif
