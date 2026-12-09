/* test.h -- running the test binary and reporting what it found. */
#ifndef HXIDE_TEST_H
#define HXIDE_TEST_H

#include "proj.h"

typedef struct {
    char  *name, *file, *status, *message;   /* status: pass, fail, crash, skip */
    int    line;
    double ms;
} test_case;

typedef struct { test_case *v; int n, cap; int pass, fail, crash, skip; } test_report;

/* Runs bin from the project root (the current directory) with filter (may be
   NULL), collecting results from HXTEST_OUT. Returns 0 if nothing failed or
   crashed, 1 if something did, -1 if it couldn't run. */
int  run_tests(const char *bin, const char *config, const char *filter, test_report *r);
int  write_junit(const char *path, const char *suite, const test_report *r);
int  read_results(const char *jsonl, test_report *r);   /* for tests and the IDE */
void test_add(test_report *r, const test_case *c);      /* takes c's strings; counts it */
void test_report_free(test_report *r);

#endif
