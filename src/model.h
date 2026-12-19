/* model.h -- what the window shows, without the window: the file tree, editing the
 * project file's excludes, compiler diagnostics, and text split into lines.
 * Kept apart from hxui so it can be tested headless. */
#ifndef HXIDE_MODEL_H
#define HXIDE_MODEL_H

#include "proj.h"

/* ---- the file tree ---------------------------------------------------------------- */
typedef struct fnode {
    char          *name, *rel;     /* rel: from the root ("" for the root itself) */
    int            is_dir, expanded, depth;
    int            kind;           /* FILE_* (files), FILE_OTHER for directories */
    int            outside;        /* a `source =` file from outside the folder, or their group */
    int            listed;         /* a file under one of the project's folders (all are, with none listed) */
    int            ext_folder;     /* a `folder =` from outside the root, shown at the top level */
    struct fnode **kids;
    int            nkids;
} fnode;

/* Everything under the root but build/, dist/ and hidden entries: directories
   first, then files, each sorted. Expanded directories in `old` stay expanded. */
fnode *ftree_scan(const project *p, const fnode *old);
void   ftree_free(fnode *n);
void   ftree_classify(fnode *n, const project *p);   /* after the project file changed */
fnode *ftree_find(fnode *root, const char *rel);
void   ftree_reveal(fnode *root, const char *rel);  /* expand the directories down to it */
/* The rows shown: the root's children, and the children of each expanded directory. */
int    ftree_rows(fnode *root, fnode ***rows);      /* count; *rows is malloc'd */
/* The same, but only what the project is made of: sources and tests (excluded
   ones too, to bring back), headers, the project file, folders with any of
   those in them, the project's folders from outside the root, and the `source =`
   files from outside, in a group at the end. With `folder =` lines, only what's
   under those folders. */
int    ftree_project_rows(fnode *root, fnode ***rows);
int    is_header_file(const char *rel);

/* ---- the project file's excludes ---------------------------------------------------- */
/* Make rel built (exclude = 0) or not (1), changing the fewest lines: drop a line
   that says the opposite about exactly this file, and add `exclude = rel` or
   `exclude = !rel` in the top section only if patterns still disagree. The
   project is loaded again into *p. 0 ok. */
/* Build Options: one key of one section of a project file's text. section is NULL for the top
   one, else "target NAME" or "config NAME" ([debug] and [release] count as configs).
   value: its lines' values joined, NULL if it has none. set: the text with the key set to value
   ("" takes it out): the first line keeps its spacing and comment, the others go, a new line goes
   after the section's last setting, and a section that isn't there goes at the end. */
char *proj_text_value(const char *text, const char *section, const char *key);
int   proj_text_has(const char *text, const char *section);       /* the section is there */
char *proj_text_set(const char *text, const char *section, const char *key, const char *value);
int proj_set_excluded(project *p, const char *rel, int exclude, char *err, size_t nerr);

/* ---- diagnostics --------------------------------------------------------------------- */
enum { DIAG_NONE, DIAG_ERROR, DIAG_WARNING, DIAG_NOTE, DIAG_FAIL, DIAG_OK, DIAG_MATCH };   /* MATCH: a search result */
typedef struct { int kind, line, col; char file[512]; } diag;
/* What a line of build or test output says: a place in a source file and how bad,
   or DIAG_OK for a success line, or DIAG_NONE. */
diag diag_parse(const char *line);

/* ---- text ------------------------------------------------------------------------------ */
typedef struct {
    char   *text;                 /* the file, NUL-terminated */
    size_t  size;
    size_t *start;                /* where each line starts */
    int     nlines;
    int     binary;               /* has NUL bytes: not shown as text */
} textdoc;
int  textdoc_load(textdoc *d, const char *path);    /* 0 ok */
void textdoc_free(textdoc *d);
/* line i (0-based) with tabs expanded to `tab` columns and the line end cut off */
void textdoc_line(const textdoc *d, int i, int tab, buf *out);

#endif
