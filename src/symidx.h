/* symidx.h -- the project's symbols without a language server: where each function, variable,
 * typedef, struct, union, enum, enumerator and macro is defined and declared, and which file
 * includes which. Go to Definition uses it when clangd isn't there (or finds nothing).
 *
 * It reads C (and the C-like parts of C++) a token at a time, at file scope only, so it knows
 * names, not types: two `static` functions with the same name are two candidates, and code
 * inside an #if that isn't built still counts. What it finds:
 *
 *   int f(int);                  f       SYM_FUNC     declaration
 *   int f(int x) { ... }         f       SYM_FUNC     definition
 *   extern int n;  int n = 1;    n       SYM_VAR      declaration, definition
 *   typedef struct s { } T;      s, T    SYM_STRUCT, SYM_TYPEDEF   definitions
 *   struct s;                    s       SYM_STRUCT   declaration
 *   enum e { A, B = 2 };         e, A, B SYM_ENUM, SYM_CONST
 *   #define M(x) ...             M       SYM_MACRO
 *   #include "a.h"               the file's includes: "a.h" (quotes kept), <stdio.h>
 *
 * Positions are (line, byte column), from 0, as the editor has them. */
#ifndef HXIDE_SYMIDX_H
#define HXIDE_SYMIDX_H

#include "model.h"
#include "util.h"

#include <stddef.h>
#include <stdint.h>

enum { SYM_FUNC = 1, SYM_VAR, SYM_TYPEDEF, SYM_STRUCT, SYM_UNION, SYM_ENUM, SYM_CONST, SYM_MACRO, SYM_CLASS };

typedef struct { char *name; int kind, def, line, col, file; } sym;   /* file: an index into files */

typedef struct {
    char    *path;               /* as given: the key */
    int64_t  mtime;              /* of what was read from disk; -1 read from an editor */
    uint64_t ver;                /* the editor version read, when mtime is -1 */
    strv     includes;           /* as written: "\"a.h\"" or "<stdio.h>" */
    int      seen;               /* for sx_sweep */
} sxfile;

typedef struct {
    sxfile *files;
    int     nfiles, capfiles;
    sym    *syms;
    int     nsyms, capsyms;
} symidx;

void sx_init(symidx *x);
void sx_free(symidx *x);
int  sx_file(const symidx *x, const char *path);    /* its index, -1 if not indexed */

/* Read a file's symbols again from its text, in place of what it had. The file's index. */
int  sx_set_text(symidx *x, const char *path, const char *text, size_t n);
/* From disk, if it changed since (by mtime): `real` is where it is, `path` the key.
   1 read again, 0 unchanged, -1 can't read it (dropped). */
int  sx_refresh_file(symidx *x, const char *path, const char *real);
void sx_drop(symidx *x, const char *path);
/* Each file is unseen; sx_refresh_file and sx_set_text see them; sx_sweep drops the unseen. */
void sx_unsee(symidx *x);
void sx_sweep(symidx *x);

/* The symbols called name, in file order: indices into syms. How many there are (out gets max). */
int  sx_lookup(const symidx *x, const char *name, int *out, int max);
const char *sx_kind_name(int kind);                 /* "function", "macro", ... */

/* Each place `name` is a whole identifier in text, outside comments, strings and character
   constants (preprocessor lines count). How many. */
typedef void (*sx_ref_fn)(void *ctx, int line, int col);
int  sx_refs(const char *text, size_t n, const char *name, sx_ref_fn fn, void *ctx);

/* What `#include` names on this line (one line of text, n bytes), with its quotes or <>:
   malloc'd, or NULL if it isn't an include. */
char *sx_include_on(const char *line, size_t n);

/* ---- a project's ---------------------------------------------------------------------------- */
int  sx_c_file(const char *rel);                    /* a C or C++ source or header, by its name */
/* What to index, as the window and `hxide symbols` name files: the C files in the tree (under
   the root, and the `source =` files from outside), then the headers of each `incdir =`
   that aren't in it (one level; "../hxui/include/hxui.h"). */
void sx_project_files(const project *p, const fnode *tree, strv *out);
/* Each of them read again if it changed, and the ones gone dropped. */
void sx_refresh_project(symidx *x, const project *p, const fnode *tree);

#endif
