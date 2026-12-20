/* edit.h -- editable text: lines, a cursor with a selection, undo and redo, search.
 * No drawing here; the code view (src/ui) draws it and feeds it keys.
 *
 * Positions are (line, byte column), both from 0. The selection runs from
 * `anchor` to `cur`; they're equal when nothing is selected. Each edit
 * replaces the selection. Undo goes back an action at a time: a run of
 * typing is one action.
 */
#ifndef HXIDE_EDIT_H
#define HXIDE_EDIT_H

#include <stddef.h>
#include <stdint.h>

typedef struct { int line, col; } epos;
typedef struct { char *s; int n, cap; } eline;

typedef struct { int kind; epos at; char *text; size_t n; epos cur, anchor; int group; } eundo;

typedef struct {
    eline   *l;
    int      n, cap;
    epos     cur, anchor;
    int      want_vis;          /* the visual column up/down aim for; -1: where the cursor is */
    int      tab;               /* columns a tab takes (4) */
    char     indent[16];        /* one level: "\t" or spaces, guessed from the file */
    int      crlf;              /* the file had \r\n: saved the same way */
    int      binary;            /* had NUL bytes: not editable */
    eundo   *undo;
    int      nundo, capundo, redo_top;   /* entries above nundo up to redo_top can be redone */
    int      group, typing;     /* the current undo group; typing: still coalescing */
    uint64_t version;           /* each change adds one */
    int      saved_undo;        /* nundo when it was saved; -1: that state can't come back */
    int      dirty_from;        /* the first line changed since the highlighter looked; -1 none */
} editor;

void ed_init(editor *e);                         /* empty: one empty line */
int  ed_load(editor *e, const char *path);       /* 0 ok */
int  ed_save(editor *e, const char *path);       /* 0 ok */
void ed_set_text(editor *e, const char *s, size_t n);   /* replaces everything; not undoable */
char *ed_text(const editor *e, size_t *n);       /* all of it, malloc'd */
void ed_free(editor *e);
int  ed_modified(const editor *e);

/* selection */
int  ed_has_sel(const editor *e);
void ed_sel_range(const editor *e, epos *from, epos *to);   /* ordered */
char *ed_sel_text(const editor *e, size_t *n);   /* malloc'd; "" if none */
void ed_select_all(editor *e);
void ed_select_word(editor *e, epos at);
void ed_select_line(editor *e, int line);
void ed_set_cursor(editor *e, epos p, int extend);   /* extend: keep the anchor */

/* moving: `extend` selects */
enum { M_LEFT, M_RIGHT, M_UP, M_DOWN, M_WORD_LEFT, M_WORD_RIGHT, M_HOME, M_END, M_DOC_START, M_DOC_END };
void ed_move(editor *e, int how, int extend);
void ed_move_lines(editor *e, int lines, int extend);   /* page up/down */

/* editing (each replaces the selection) */
void ed_insert(editor *e, const char *s, size_t n);     /* typing goes here, a character at a time */
void ed_paste(editor *e, const char *s, size_t n);      /* its own undo step */
void ed_newline(editor *e);                     /* keeps the indent, one more after { */
void ed_backspace(editor *e, int word);
void ed_delete(editor *e, int word);
void ed_tab(editor *e, int outdent);            /* indent the selected lines, or insert one level */
void ed_toggle_comment(editor *e, const char *prefix);   /* "// " on each selected line, or off */
int  ed_undo(editor *e);                        /* 0 if there was nothing */
int  ed_redo(editor *e);
void ed_break_typing(editor *e);                /* the next typing starts a new undo step */

/* finding */
enum { FIND_CASE = 1, FIND_WORD = 2, FIND_BACK = 4 };
/* The next match after the cursor (before it, with FIND_BACK), wrapping; selects it. 0 if found. */
int  ed_find(editor *e, const char *needle, int flags);
int  ed_find_at(const editor *e, int line, int from_col, const char *needle, int flags);   /* column, or -1 */
int  ed_replace(editor *e, const char *needle, const char *with, int flags);   /* the selected match, then find the next */
int  ed_replace_all(editor *e, const char *needle, const char *with, int flags);   /* how many; one undo step */
/* Each of n spans (at[i], len[i] bytes on that line), in order and not overlapping, becomes
   `with`: one undo step. How many were replaced (a span past its line's end isn't). */
int  ed_replace_spans(editor *e, const epos *at, const int *len, int n, const char *with);

/* columns: tabs expand, a code point is one column */
int  ed_vis_col(const editor *e, int line, int col);
int  ed_col_at_vis(const editor *e, int line, int vis);

#endif
