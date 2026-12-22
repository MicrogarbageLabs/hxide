// proj.h -- the project file (NAME.hxproj) and which files it builds.
//
// The project's root is the directory the project file is in. Every C, C++
// and assembly file under it is built, except what `exclude` names; files
// that `test` names go only into the test binary. With `folder =` lines, only
// the files under those folders are (they may be outside the root).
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
//     env     = ASAN_OPTIONS=detect_leaks=0  # set for the tests and the debugged program
//     folder  = src ../common    # what's in the project (default: the root)
//     defines = USE_X LEVEL=2    # -D for each
//
// A Rust project needs no project file: a folder with a Cargo.toml opens as one,
// cargo builds it, and the file classes come from cargo's layout (src/ is built,
// tests/ and benches/ are tests; nothing is left out by hand). A .hxproj beside
// the Cargo.toml with `build = cargo` does the same and can add `args =`, and
// `main =` to pick which of several programs is debugged.
//
//     [debug]                    # added to the above (default -O0 -g3)
//     cflags = -O0 -g3 -fsanitize=address
//     ldflags = -fsanitize=address
//     [release]                  # default -O2 -DNDEBUG
//     cflags = -O2 -DNDEBUG
//     [config size]              # a configuration of your own: nothing by default
//     cflags = -Os -g
//
//     [target basic]             # a variant: any key above, for this variant only
//     defines = WIDGET_BASIC     # lists add to the project's; single values replace them
//     exclude = src/pro/**
//     [target pro]
//     defines = WIDGET_PRO
//     [target pro-cli]           # another program from the same sources
//     name    = widget-cli       # its own name: dist/pro-cli/<config>/widget-cli
//     defines = WIDGET_PRO NO_GUI
//
//     [package linux]            # what `hxide dist` makes: dist/packages/<folder>/ and its archive
//     targets = basic pro        # their programs, built (release) and stripped
//     files   = fonts LICENSE packaging/README-linux.txt -> README.txt
//     folder  = widget-linux-x86_64     # default: <name>-<package>
//     archive = tar.gz           # tar.gz, zip or none; default zip if a program is a Windows one
//     crlf    = *.txt            # Windows line ends for these (in the package)
//     strip   = no               # keep the symbols
//
// With targets, each builds into its own folders: build/obj/<target>/<config>/,
// dist/<target>/<config>/. Loading a project picks one; the first is the default.
// Keys that take lists may repeat; each line adds to the list.
#ifndef HXIDE_PROJ_H
#define HXIDE_PROJ_H

#include "util.h"

typedef struct { strv cflags, cxxflags, ldflags, libs, defines; int given; } flagset;
typedef struct { char *name; flagset f; } pconfig;

/* [package NAME]: what `hxide dist` hands out -- a folder and an archive of it */
typedef struct {
    char *name;
    strv  targets;     /* targets = : whose programs (or libraries) go in, built and stripped; none: the project's */
    strv  files;       /* files = : pairs, from (the root's) and to (in the package); "a -> b" renames */
    strv  crlf;        /* crlf = : patterns of files in the package given Windows line ends */
    char *archive;     /* archive = tar.gz | zip | none; NULL: zip when a program is a Windows one, else tar.gz */
    char *folder;      /* folder = : its name, and its archive's; NULL: <project>-<package> */
    int   nostrip;     /* strip = no */
} ppackage;

typedef struct {
    char   *root;            /* absolute, no trailing slash */
    char   *file;            /* the project file, absolute */
    char   *name, *kind, *main, *std_c, *std_cxx;
    char   *output;          /* what's built is called this: the target's name =, else the project's name */
    char   *cc, *cxx, *ar;   /* compilers: the file's (or its target's), else HXIDE_CC/CXX/AR, else clang, clang++, ar */
    flagset base;
    pconfig *configs;        /* debug, release, then [config NAME]s in the file's order */
    int     nconfigs;
    strv    targets;         /* [target NAME]s, in order; none: the project is one variant */
    char   *target;          /* the one loaded; NULL if there are none */
    strv    folders;         /* folder = : what's in the project, relative to the root; none: the root */
    strv    incdirs, exclude, test;
    strv    extern_src;      /* source = : files outside the root, as written (relative to it) */
    strv    args;            /* args = : what the program is debugged with */
    strv    env;             /* env = NAME=VALUE ...: set for the tests and the program debugged */
    ppackage *packages;      /* [package NAME]s, in order */
    int     npackages;
    int     test_given;
    int     cargo;           /* built by cargo: Cargo.toml, or build = cargo */
    char   *manifest;        /* <root>/Cargo.toml, for a cargo project */
} project;

/* path: a .hxproj file, a Cargo.toml, or a directory to look in (and above: the
   nearest folder with either; a .hxproj wins over a Cargo.toml beside it). 0 ok; else err says why. */
/* The text of a new NAME.hxproj (what `hxide init` writes): every C/C++ file under its folder built. */
char *proj_template(const char *name);
int  proj_load(const char *path, project *p, char *err, size_t nerr);
/* ... with the variant `target` applied (NULL: the first, if there are any) */
int  proj_load_target(const char *path, const char *target, project *p, char *err, size_t nerr);
void proj_free(project *p);
/* sets p's env = variables in this process (for what it runs); with restore, puts back what was there */
void proj_env(const project *p, strv *saved);
void proj_env_restore(strv *saved);
const flagset *proj_config(const project *p, const char *cfg);   /* NULL: no such config */
char *proj_outdir(const project *p, const char *cfg);           /* "<cfg>", or "<target>/<cfg>" */
/* Does cfg make Windows programs (named NAME.exe)? What the project says it builds for decides: --target= (or
   -target) in its flags, else the compiler's name (x86_64-w64-mingw32-gcc, arm-none-eabi-gcc). When neither
   says, it's for the system hxide runs on: a Windows one if host_windows. */
int   proj_makes_exe(const project *p, const char *cfg, int host_windows);
/* Removes what hxide makes in dist/ (each config's and target's folder, packages/), and dist/ itself only
   if that empties it: a project may keep files of its own there. The root must be the current directory. */
int  proj_clean_dist(const project *p);

/* Which files (paths relative to the root, sorted). */
enum { FILE_SOURCE, FILE_TEST, FILE_EXCLUDED, FILE_OTHER };
int  proj_classify(const project *p, const char *rel);   /* FILE_* */
int  proj_in_folders(const project *p, const char *rel); /* with folder = lines: under one of them */
void proj_scan(const project *p, strv *sources, strv *tests, strv *excluded);

/* gitignore-style matching, exposed for tests */
int  glob_match(const char *pattern, const char *path);
int  pattern_matches(const char *pattern, const char *rel);
int  is_source_file(const char *rel);
int  is_cxx_file(const char *rel);

#endif
