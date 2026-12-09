/* cargo.h -- building, testing and cleaning a Rust project with cargo.
 *
 * Cargo's output goes where hxide's own does: its working files under
 * build/cargo/ (CARGO_TARGET_DIR), and the programs it makes copied to
 * dist/<config>/, debug being cargo's dev profile. Diagnostics are cargo's
 * short form (src/main.rs:3:5: error[E0425]: ...), so the output pane can open
 * them. `cargo test` output is read as it goes: each test's result, and for a
 * failure where it panicked and what it said, into the same report the C
 * tests make (and JUnit from it).
 */
#ifndef HXIDE_CARGO_H
#define HXIDE_CARGO_H

#include "build.h"
#include "test.h"

/* Puts $CARGO_HOME/bin (or ~/.cargo/bin) at the end of $PATH if cargo isn't in
   it already, as rustup leaves it for login shells only: a window started from
   the desktop finds cargo and rust-analyzer too. */
void rust_path_setup(void);

/* Builds (o->tests == 0) or builds and runs the tests (filter may be NULL),
   from the project root (the current directory). Returns -1 if it didn't build;
   else for a build 0, for tests 0 if all passed, 1 if any failed. t is filled
   for tests (free it either way). */
int  cargo_run(const project *p, const build_opts *o, const char *filter, build_result *r, test_report *t);
int  cargo_clean(const project *p, const char *config);   /* config NULL: everything */
char *rust_sysroot(void);                                   /* rustc --print sysroot; NULL if no rustc */
char *rust_commit(void);                                    /* rustc's commit hash (std's paths are /rustc/<it>/); NULL if unknown */

/* Reading libtest's output a line at a time (exposed for tests). */
typedef struct {
    char *target;            /* the source being tested: "src/lib.rs" from "Running unittests src/lib.rs (...)" */
    int   section;           /* in a "---- NAME stdout ----" section: the case's index + 1 */
    int   panic;             /* reading the lines after "panicked at" */
    int   ran;               /* a "running N tests" line was seen */
    buf   msg;
} libtest;

void libtest_line(libtest *s, const char *line, test_report *r);   /* line without its newline or colour */
void libtest_end(libtest *s, test_report *r);

#endif
