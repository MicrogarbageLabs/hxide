// proj.h -- the project file (NAME.hxproj) and which files it builds.
//
// The project's root is the directory the project file is in. Every C, C++
// and assembly file under it is built, except what `exclude` names; files
// that `test` names go only into the test binary.
//
//     # hello.hxproj
//     name    = hello
//     kind    = exe              # exe | lib (static) | shared
//     main    = src/main.c       # left out of the test binary; found if not given
//     std.c   = c17
//     std.cxx = c++20
//     incdir  = include
//     cflags  = -Wall -Wextra    # C and C++
//     cxxflags = -fno-exceptions # C++ only
//     ldflags =
//     libs    = m pthread
//     exclude = third_party/**   # gitignore-style; later lines win
//     exclude = !third_party/keep.c
//     test    = tests/**         # default: tests/** and test/**
//     source  = ../lib/x.c       # a file from outside the folder, built in too
//     args    = --verbose in.txt # the program's arguments when it's debugged
//
//     [debug]                    # added to the above (default -O0 -g3)
//     cflags = -O0 -g3 -fsanitize=address
//     ldflags = -fsanitize=address
//     [release]                  # default -O2 -DNDEBUG
//     cflags = -O2 -DNDEBUG
//
// Keys that take lists may repeat; each line adds to the list.
#ifndef HXIDE_PROJ_H
#define HXIDE_PROJ_H

#include "util.h"

typedef struct { strv cflags, cxxflags, ldflags, libs; int given; } flagset;

typedef struct {
    char   *root;            /* absolute, no trailing slash */
    char   *file;            /* the project file, absolute */
    char   *name, *kind, *main, *std_c, *std_cxx;
    char   *cc, *cxx, *ar;   /* compilers: HXIDE_CC/CXX/AR, else the file's, else clang, clang++, ar */
    flagset base, debug, release;
    strv    incdirs, exclude, test;
    strv    extern_src;      /* source = : files outside the root, as written (relative to it) */
    strv    args;            /* args = : what the program is debugged with */
    int     test_given;
} project;

/* path: a .hxproj file, or a directory to look in (and above). 0 ok; else err says why. */
int  proj_load(const char *path, project *p, char *err, size_t nerr);
void proj_free(project *p);
const flagset *proj_config(const project *p, const char *cfg);   /* NULL: not debug or release */

/* Which files (paths relative to the root, sorted). */
enum { FILE_SOURCE, FILE_TEST, FILE_EXCLUDED, FILE_OTHER };
int  proj_classify(const project *p, const char *rel);   /* FILE_* */
void proj_scan(const project *p, strv *sources, strv *tests, strv *excluded);

/* gitignore-style matching, exposed for tests */
int  glob_match(const char *pattern, const char *path);
int  pattern_matches(const char *pattern, const char *rel);
int  is_source_file(const char *rel);
int  is_cxx_file(const char *rel);

#endif
