/* ui.h -- the hxide window, drawn with hxui.
 *
 *   +---------------------------------------------------------------+
 *   | toolbar: Build  Test  Clean  Stop   [debug|release]           |
 *   +-----------+---------------------------------------------------+
 *   | file tree |  code view (read-only for now)                    |
 *   |           |                                                   |
 *   |           +---------------------------------------------------+
 *   |           |  output: build and test, errors clickable         |
 *   +-----------+---------------------------------------------------+
 *   | status                                                        |
 *   +---------------------------------------------------------------+
 *
 * Each pane is a clipping surface with a body inside that draws only the
 * rows that show. Builds and tests run as a child `hxide` process (the same
 * command line CI uses); a thread reads its output and posts it to the UI.
 */
#ifndef HXIDE_UI_H
#define HXIDE_UI_H

#include "edit.h"
#include "hxui.h"
#include "lsp.h"
#include "model.h"
#include "proj.h"

#include <pthread.h>
#include <sys/types.h>

typedef struct { char *text; diag d; } out_line;

/* what clangd says about a place in a file */
typedef struct { int line, col, end_line, end_col, severity; char *msg; } ldiag;   /* severity 1 error .. 4 hint */

/* a completion clangd offered */
typedef struct { char *label, *insert, *detail, *filter, *sort; int kind, has_range; epos from; } citem;

/* an open file: kept while hxide runs, so switching files keeps unsaved edits */
typedef struct {
    char    *rel;
    editor   ed;
    int      ok;                 /* loaded as text */
    int      lang;               /* LANG_* for colours */
    int     *hl;                 /* the highlighter's state at the start of each line */
    int      hl_cap, hl_valid;   /* hl[0..hl_valid] are right */
    hxu_unit y, x;               /* scrolled by */
    int      mark_line;          /* 1-based, 0 none: the line jumped to */
    int64_t  mtime;              /* on disk when loaded or saved */
    int      lsp_open;           /* clangd has it */
    uint64_t lsp_version;        /* the editor version clangd has */
    ldiag   *diags;
    int      ndiags;
} doc;

/* a one-line text field (the find bar's) */
typedef struct field {
    struct app *a;
    editor      ed;
    hxu_unit    x;               /* scrolled by */
    void      (*changed)(struct app *a, struct field *f);
    int       (*key)(struct app *a, struct field *f, const hxu_key *k);   /* 1: handled */
    const char *hint;
} field;

typedef struct app {
    hxu        *ui;
    project     proj;
    hxu_font   *mono, *sans;
    char       *mono_ttf, *sans_ttf;           /* the fonts' bytes, kept while they're used */
    hxu_unit    fs;                            /* text size */
    hxu_unit    row_h, ascent, char_w;         /* the mono font's line, baseline and cell */
    hxu_unit    tree_w, out_h;                 /* where the splitters are */

    hxu_surface *toolbar, *status, *vsplit, *hsplit;
    hxu_surface *tree_pane, *tree_body, *code_pane, *code_body, *out_pane, *out_body;
    hxu_surface *config_btn;

    /* the file tree */
    fnode      *tree;
    fnode     **rows;
    int         nrows, tree_hover;
    hxu_unit    tree_scroll;
    char       *selected;                      /* rel of the file shown */

    /* the code view */
    doc       **docs;
    int         ndocs;
    doc        *cur;                           /* the one shown; NULL before any */
    char       *doc_rel;                       /* cur->rel, or NULL */
    int         caret_on;
    uint64_t    blink_due;                     /* hxu_time_us of the next blink */
    uint64_t    last_click;                    /* for double and triple clicks */
    int         clicks, click_line;

    /* the find bar */
    hxu_surface *find_bar, *find_box, *repl_box;
    field       find, repl;
    int         find_open, repl_open, find_flags;
    epos        find_from;                     /* where incremental search starts */
    int         close_warned;

    /* clangd (lang.c) */
    lsp        *lsp;
    int         lsp_posted;                    /* a drain is on its way to the UI thread (atomic) */
    uint64_t    sync_due;                      /* send edits to clangd then; 0 none */
    hxu_surface *comp_pop;
    citem      *items;
    int         nitems, *shown, nshown, csel, ctop;
    int         comp_open, comp_id, comp_incomplete, comp_waiting;
    epos        comp_start;                    /* where the word being completed starts */
    doc        *comp_doc;
    int         def_id;
    struct { char *rel; epos at; } back[32];   /* where F12 came from: Alt+Left goes back */
    int         nback;

    /* the output */
    out_line   *out;
    int         nout, capout, out_hover, out_follow;
    hxu_unit    out_scroll;

    /* the running build or test */
    const char *config;                        /* "debug" or "release" */
    pid_t       pid;
    int         out_fd;                        /* the child's output, read by `reader` */
    char       *running;                       /* "build", "test", "clean"; NULL when idle */
    pthread_t   reader;
    pthread_mutex_t mtx;
    buf         pending;                       /* read, not yet shown (under mtx) */
    int         posted, eof, exit_status;      /* (under mtx) */
    buf         partial;                       /* an unfinished last line */
    char        status_text[256];
    int         status_kind;                   /* DIAG_* colour for the status */

    /* scripted runs, for tests and screenshots */
    char       *shot;                          /* write a screenshot here and quit */
    int         shot_after;                    /* ... once idle this many frames */
} app;

/* app.c */
int  ui_main(const char *project_path, int argc, char **argv);
void app_relayout(app *a);
void app_open(app *a, const char *rel, int line);       /* show a file, jump to a line */
void app_run(app *a, const char *cmd);                  /* build, test or clean in the background */
void app_stop(app *a);
void app_status(app *a, int kind, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void app_toggle_exclude(app *a, const char *rel);

/* views.c */
void tree_build(app *a, hxu_surface *pane);
void tree_refresh(app *a);                              /* rows again after expanding, rescans */
void out_build(app *a, hxu_surface *pane);
void out_clear(app *a);
void out_add(app *a, const char *line);
void out_add_at(app *a, const char *line, int kind, const char *file, int ln, int col);   /* a known place */

/* code.c */
void code_build(app *a, hxu_surface *pane);
void code_scroll_to_line(app *a, int line);
void code_changed(app *a);                              /* after an edit: scroll to the caret, mark modified */
doc *doc_find(app *a, const char *rel);
doc *doc_open(app *a, const char *rel);                 /* loaded, or the one already open */
int  doc_save(app *a, doc *d);                          /* 0 ok */
int  docs_save_all(app *a);                             /* how many were saved; -1 if one failed */
int  docs_modified(app *a);
void docs_free(app *a);
void find_show(app *a, int replace);
void find_hide(app *a);
void project_search(app *a);
void caret_wake(app *a, uint64_t now);                  /* the root's "wake" */
void caret_kick(app *a);                                /* shown now, blinking from now */
void code_caret_xy(app *a, hxu_unit *x, hxu_unit *y);   /* the caret's bottom left, in the code pane */

/* lang.c: clangd */
void lang_start(app *a);
void lang_stop(app *a);
void lang_opened(app *a, doc *d);                       /* a C/C++ file was opened */
void lang_edited(app *a, doc *d);                       /* after typing: sync soon */
void lang_saved(app *a, doc *d);
void lang_tick(app *a, uint64_t now);                   /* the root's "wake" */
void lang_typed(app *a, const char *text);              /* after a character went in */
void lang_after_key(app *a, const hxu_key *k);          /* after an editing key: the popup follows or closes */
void lang_build_popup(app *a);
void lang_free(app *a);
void lang_complete(app *a, int explicit_);              /* Ctrl+Space */
int  lang_comp_key(app *a, const hxu_key *k);           /* the popup's keys; 1 if it took it */
void lang_comp_close(app *a);
void lang_goto_def(app *a);                             /* F12, Ctrl+click */
void lang_go_back(app *a);                              /* Alt+Left */
const ldiag *lang_diag_at(doc *d, int line, int col);  /* the worst on the line, nearest col; NULL none */

/* drawing helpers, views.c */
enum {
    C_BG = 0xFF1E1F22u, C_PANEL = 0xFF2B2D30u, C_TEXT = 0xFFDFE1E5u, C_DIM = 0xFF8C8F94u,
    C_FAINT = 0xFF5A5D63u, C_ACCENT = 0xFF3574F0u, C_ERROR = 0xFFF75464u, C_WARN = 0xFFE5C07Bu,
    C_OK = 0xFF5FB865u, C_SEL = 0xFF2E436Eu, C_HOVER = 0xFF35373Bu, C_MARK = 0xFF3B3A26u,
    C_LINE = 0xFF393B40u, C_TEST = 0xFFC77DBBu
};
hxu_unit text_width(hxu_font *f, hxu_unit size, const char *s);
hxu_color diag_color(int kind);
void scroll_by(hxu_unit *scroll, int32_t wheel, hxu_unit step, hxu_unit content, hxu_unit view);

#endif
