/* build.h -- compiling and linking a project.
 *
 * Everything the build makes goes under the root's build/ and dist/:
 *
 *   build/obj/<config>/<source path>.o     objects (and .d dependencies, .cmd commands, .log output)
 *   build/<config>/<name>-tests            the test binary
 *   build/<config>/run_tests_<name>        ... when the tests use hxci's hxtests.h
 *   build/<config>/run_tests_<file>        ... one per test file with HXTESTS_MAIN(), if several have it
 *   build/compile_commands.json            for clangd and the editor
 *   dist/<config>/<name>                   what you ship: the program, lib<name>.a or lib<name>.so
 *
 * A project with targets (variants) has <target>/<config> where <config> is.
 *
 * An object is rebuilt when its source or any header it read is newer, or
 * when its command changed (flags, compiler, config). Up to `jobs` compiles
 * run at once; each one's output is shown whole when it finishes.
 */
#ifndef HXIDE_BUILD_H
#define HXIDE_BUILD_H

#include "proj.h"

typedef struct {
    const char *config;      /* "debug", "release" or one of the project's own */
    int  jobs;               /* 0: the number of CPUs */
    int  verbose;            /* print each command */
    int  tests;              /* build the test binary too */
} build_opts;

typedef struct {
    int  compiled, up_to_date, failed;
    int  linked;             /* the output (or test binary) was linked again */
    char *output;            /* dist/<config>/... ; owned */
    char *test_binary;       /* build/<config>/<name>-tests, if tests were built; owned */
    int   hxci;              /* the tests use hxci's hxtests.h (test_binary is run_tests_<name>) */
    strv  test_binaries;     /* hxci: every test binary (the first is test_binary). One per test file
                                with HXTESTS_MAIN(), run_tests_<file>, when there's more than one */
} build_result;

/* 0 if it all built. The project root must be the current directory. */
int  build(const project *p, const build_opts *o, build_result *r);
void build_result_free(build_result *r);
const char *toolchain_path_setup(void);  /* toolchain/bin beside hxide put first in PATH; NULL if none */
const char *hxtest_include_dir(void);   /* where hxtest.h is; NULL if not found */

#endif
