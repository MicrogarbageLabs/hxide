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

#include "hxui.h"
#include "model.h"
#include "proj.h"

#include <pthread.h>
#include <sys/types.h>

typedef struct { char *text; diag d; } out_line;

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
    textdoc     doc;
    int         doc_ok;
    char       *doc_rel;
    int         mark_line;                     /* 1-based, 0 none: the line jumped to */
    hxu_unit    code_y, code_x;                /* scrolled by */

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
void code_build(app *a, hxu_surface *pane);
void code_scroll_to_line(app *a, int line);
void out_build(app *a, hxu_surface *pane);
void out_clear(app *a);
void out_add(app *a, const char *line);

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
