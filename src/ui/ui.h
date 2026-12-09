/* ui.h -- the hxide window, drawn with hxui.
 *
 *   +---------------------------------------------------------------------+
 *   | menu bar: File Edit Build Debug                                     |
 *   | toolbar: file icons | build icons [debug v] | debug icons           |
 *   +-----------+-------------------------------------+-------------------+
 *   | file tree |  code view                          | debug: watches,   |
 *   |           |                                     | the call stack    |
 *   |           +-------------------------------------+ and each frame's  |
 *   |           |  output: build, test, the program   | locals            |
 *   +-----------+-------------------------------------+-------------------+
 *   | status                                                        |
 *   +---------------------------------------------------------------+
 *
 * Each pane is a clipping surface with a body inside that draws only the
 * rows that show. Builds and tests run as a child `hxide` process (the same
 * command line CI uses); a thread reads its output and posts it to the UI.
 */
#ifndef HXIDE_UI_H
#define HXIDE_UI_H

#include "debug.h"
#include "edit.h"
#include "hxui.h"
#include "lsp.h"
#include "model.h"
#include "proj.h"

#include <pthread.h>
#include <sys/types.h>

typedef struct { char *text; diag d; } out_line;

#define MENUBAR_H HXU_DP(26)
#define TOOLBAR_H HXU_DP(36)
#define TOP_H     (MENUBAR_H + TOOLBAR_H)
#define TABS_H    HXU_DP(32)

/* toolbar icons (chrome.c) */
enum { IC_NONE, IC_NEW, IC_NEW_DIR, IC_OPEN, IC_SAVE, IC_SAVE_ALL, IC_CLOSE, IC_BUILD, IC_REBUILD, IC_CLEAN, IC_TEST,
       IC_STOP_BUILD, IC_DEBUG, IC_PAUSE, IC_STOP, IC_OVER, IC_INTO, IC_OUT, IC_FOLDER, IC_FILE, IC_TRASH };

enum { BROWSE_OPEN, BROWSE_NEW_FILE, BROWSE_NEW_DIR };

struct app;
/* a row of a popup menu */
typedef struct mitem {
    char       *label;
    const char *keys;            /* shown on the right; NULL none */
    int         check;           /* 1 a dot, 0 none, -1 can't be ticked */
    int         live, sep;       /* can be chosen; a line between groups */
    void      (*run)(struct app *a, void *arg);
    void       *arg;
} mitem;

/* what clangd says about a place in a file */
typedef struct { int line, col, end_line, end_col, severity; char *msg; } ldiag;   /* severity 1 error .. 4 hint */

/* a completion clangd offered */
typedef struct { char *label, *insert, *detail, *filter, *sort; int kind, has_range; epos from; } citem;

/* an open file: kept while hxide runs, so switching files keeps unsaved edits */
typedef struct {
    char    *rel;
    char    *abs;                /* the real path: what the debugger calls it */
    editor   ed;
    int      ok;                 /* loaded as text */
    int      lang;               /* LANG_* for colours */
    int     *hl;                 /* the highlighter's state at the start of each line */
    int      hl_cap, hl_valid;   /* hl[0..hl_valid] are right */
    hxu_unit y, x;               /* scrolled by */
    int      mark_line;          /* 1-based, 0 none: the line jumped to */
    int      bp_n, bp_caret;
    uint64_t used;               /* when it was last shown: closing goes back to the one before */     /* lines and caret line when last seen: breakpoints move with edits */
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
    hxu_unit    tree_w, out_h, dbg_w;          /* where the splitters are */

    hxu_surface *toolbar, *menubar, *status, *vsplit, *hsplit, *dsplit;
    hxu_surface *tree_pane, *tree_body, *code_pane, *code_body, *out_pane, *out_body;
    /* the menu bar, toolbar, menus and tooltips (chrome.c) */
    hxu_surface *cfg_btn, *scrim, *menu_pop, *tip, *menu_prev_focus, *tip_for;
    hxu_surface *tools[32];
    int         ntools, nseps, cfg_hover, bar_hover;
    hxu_unit    seps[8];
    mitem      *mitems;
    int         nmitems, menu_sel, menu_bar, menu_open;
    uint64_t    tip_due;
    char        tip_text[160];

    /* the dialog box (dialogs.c, which keeps the rest) */
    hxu_surface *dlg_scrim, *dlg_box, *dlg_input;

    /* the project explorer (views.c) and the file browser under it (browser.c) */
    hxu_surface *proj_head, *bsplit, *bro_head, *bro_body;
    hxu_unit    ex_h;                          /* the explorer's height, header included */
    struct bnode *bro_root, **bro_rows;
    int         bro_nrows, bro_cap, bro_hover, bro_hidden, bro_up_hover;
    int         bro_press, bro_dragging, bro_drop;
    hxu_unit    bro_press_x, bro_press_y, bro_scroll;
    char       *bro_sel;                       /* the browser's picked row, by path */
    strv        fclip;                         /* paths cut or copied, for Paste */
    int         fclip_cut;
    fnode      *tree;
    fnode     **rows;
    int         nrows, tree_hover;
    hxu_unit    tree_scroll;
    char       *selected;                      /* rel of the file shown */

    /* the code view */
    doc       **docs;
    int         ndocs;
    doc        *cur;                           /* the one shown; NULL before any */
    uint64_t    use_clock;
    int         title_unsaved;                 /* the title says "*" */
    /* the tabs (tabs.c): a->docs in their order */
    hxu_surface *tabs;
    hxu_unit    tab_scroll;
    int         tab_hover, tab_hover_close, tab_drag;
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
    doc        *close_doc_warned;              /* Ctrl+W on an unsaved file warned once */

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

    /* the debugger (debugview.c) */
    dbg         dbg;
    int         dbg_posted;                    /* a pump is on its way to the UI thread (atomic) */
    int         dbg_shown, debug_after_build;
    hxu_surface *dbg_pane, *dbg_body, *watch_box;
    field       watch;
    int         watch_editing;
    struct drow { int kind, depth, index; dnode *n; } *drows;
    int         ndrows, drows_cap, dbg_hover;
    hxu_unit    dbg_scroll;
    char       *exec_path, *sel_path;          /* real paths of the top frame and the one looked at */
    int         exec_line, sel_line;
    buf         prog_out;                      /* the program's unfinished last line */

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
void app_set_config(app *a, const char *cfg);           /* "debug" or "release" */
void app_quit(app *a);                                  /* warns once if files aren't saved */

/* chrome.c */
void chrome_build(app *a);
void chrome_free(app *a);
void chrome_refresh(app *a);                            /* buttons enabled or not: draw them again */
void chrome_tick(app *a, uint64_t now);                 /* the root's "wake": tooltips */
int  chrome_key(app *a, const hxu_key *k);              /* a shortcut; 1 if it was one */
void icon_draw(hxu_canvas *c, int icon, hxu_rect r, hxu_color col, hxu_color bg);
void menu_popup(app *a, hxu_unit gx, hxu_unit gy, const mitem *items, int n);   /* at a point in the window */
void menu_bar_open(app *a, int i);
void menu_close(app *a);
void tip_hide(app *a);

/* dialogs.c */
void dialog_build(app *a);
void dialog_free(app *a);
void dialog_prompt(app *a, const char *title, const char *initial, const char *hint, void (*done)(app *, const char *));
void dialog_confirm(app *a, const char *question, const char *yes_label, void (*yes)(app *));
void dialog_browse(app *a, int mode);                   /* BROWSE_*: a path, with its folder listed */
void dialog_new_file(app *a);
void dialog_new_folder(app *a);
void dialog_open_file(app *a);
void dialog_quick_open(app *a);                         /* the project's files, narrowed as you type */
void dialog_trash_file(app *a);                         /* the file being edited, asked first */
int  trash_path(app *a, const char *path);              /* closes its files (not if unsaved); 0 ok */
int  dialog_open(app *a);

/* debugview.c */
void dview_init(app *a);
void dview_build(app *a, hxu_surface *pane);
void dview_free(app *a);
void debug_start(app *a);                               /* F5: build, then run it under the debugger */
void debug_built(app *a, int ok);                       /* the build debug_start asked for ended */
void debug_continue_or_start(app *a);
void debug_toggle_bp(app *a);                           /* F9 at the caret */
void debug_add_watch_at_caret(app *a);                  /* Shift+F9 */
int  debug_busy(app *a);                                /* for screenshots: waiting on the debugger */
char *doc_real_path(app *a, const char *rel);

/* tabs.c */
void tabs_build(app *a, hxu_surface *pane);
void tabs_reveal(app *a);                               /* the shown file's tab in view, drawn again */
void tabs_step(app *a, int dir);                        /* the next (1) or previous (-1) tab */
void tabs_close_all(app *a);                            /* unsaved ones stay */

/* browser.c */
void browser_build(app *a, hxu_surface *pane);
void browser_free(app *a);
void browser_refresh(app *a);                           /* read the folders again */
void browser_set_root(app *a, const char *path);
void file_menu(app *a, const char *path, int is_dir, hxu_unit gx, hxu_unit gy, int in_browser);   /* right-click */

/* views.c */
void tree_build(app *a, hxu_surface *pane);
#define PANE_HEAD_H HXU_DP(24)                          /* "PROJECT", "FILES" */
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
void doc_close(app *a, doc *d);                         /* warns once if it isn't saved */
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
hxu_surface *field_new(app *a, field *f, hxu_surface *parent, const char *name, hxu_unit top, const char *hint,
                       void (*changed)(app *, field *), int (*key)(app *, field *, const hxu_key *));

/* lang.c: clangd */
void lang_start(app *a);
void lang_stop(app *a);
void lang_opened(app *a, doc *d);                       /* a C/C++ file was opened */
void lang_edited(app *a, doc *d);                       /* after typing: sync soon */
void lang_saved(app *a, doc *d);
void lang_closed(app *a, doc *d);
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
    C_LINE = 0xFF393B40u, C_TEST = 0xFFC77DBBu, C_EXEC = 0xFF45441Eu, C_FRAME = 0xFF243A2Cu,
    C_BREAK = 0xFFE5484Du, C_CHANGED = 0xFFF0A35Eu
};
hxu_unit text_width(hxu_font *f, hxu_unit size, const char *s);
hxu_color diag_color(int kind);
void scroll_by(hxu_unit *scroll, int32_t wheel, hxu_unit step, hxu_unit content, hxu_unit view);

#endif
