/* chrome.c -- the menu bar, the toolbar, popup menus and tooltips.
 *
 * Every command is a row in one table: its label, shortcut, icon, what it
 * does and when it can. The menus and the toolbar are made from that table,
 * and so are the keyboard shortcuts, so the three never disagree.
 *
 * A popup menu sits on a "scrim" that covers the window while it's open: a
 * click anywhere else closes the menu, and moving along the menu bar switches
 * menus. Context menus (menu_popup) use the same machinery.
 */
#define _XOPEN_SOURCE 700
#include "ui.h"

#include <stdint.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MI_H   HXU_DP(24)       /* a menu row */
#define SEP_H  HXU_DP(9)        /* a line between groups */
#define BTN_W  HXU_DP(30)
#define BTN_H  HXU_DP(28)
#define TIP_US 600000           /* hover this long for a tooltip */

/* ---- icons ---------------------------------------------------------------------------- */
/* Drawn on a 16 x 16 grid scaled to the rect. */

static hxu_path *P;
static hxu_rect R;
#define X(v) (R.x + (hxu_unit)((v) * R.w / 16))
#define Y(v) (R.y + (hxu_unit)((v) * R.h / 16))
#define U(v) ((hxu_unit)((v) * R.w / 16))

static void mv(float x, float y) { hxu_path_move(P, X(x), Y(y)); }
static void ln(float x, float y) { hxu_path_line(P, X(x), Y(y)); }
static void stroke(hxu_canvas *c, float w, hxu_color col) { hxu_stroke_path(c, P, U(w), HXU_CAP_ROUND, HXU_JOIN_ROUND, 0, col); hxu_path_reset(P); }
static void fill(hxu_canvas *c, hxu_color col) { hxu_fill_path(c, P, HXU_NONZERO, col); hxu_path_reset(P); }
static void seg(hxu_canvas *c, float x0, float y0, float x1, float y1, float w, hxu_color col) {
    hxu_line(c, X(x0), Y(y0), X(x1), Y(y1), U(w), HXU_CAP_ROUND, col);
}

static void page(hxu_canvas *c, hxu_color col) {
    mv(3, 1); ln(10, 1); ln(13, 4); ln(13, 15); ln(3, 15); hxu_path_close(P);
    stroke(c, 1.3f, col);
    mv(10, 1); ln(10, 4); ln(13, 4);
    stroke(c, 1.1f, col);
}

static void floppy(hxu_canvas *c, float ox, float oy, float s, hxu_color col, hxu_color bg) {
#define FX(v) (ox + (v) * s)
#define FY(v) (oy + (v) * s)
    mv(FX(1), FY(1)); ln(FX(12), FY(1)); ln(FX(15), FY(4)); ln(FX(15), FY(15)); ln(FX(1), FY(15)); hxu_path_close(P);
    hxu_fill_path(c, P, HXU_NONZERO, bg);
    stroke(c, 1.3f, col);
    mv(FX(4.5f), FY(1)); ln(FX(4.5f), FY(5)); ln(FX(10.5f), FY(5)); ln(FX(10.5f), FY(1));
    stroke(c, 1.1f, col);
    mv(FX(4), FY(15)); ln(FX(4), FY(9.5f)); ln(FX(12), FY(9.5f)); ln(FX(12), FY(15));
    stroke(c, 1.1f, col);
#undef FX
#undef FY
}

static void dot(hxu_canvas *c, hxu_color col) { hxu_fill_ellipse(c, (hxu_rect){ X(6.2f), Y(11.6f), U(3.6f), U(3.6f) }, col); }

void icon_draw(hxu_canvas *c, int icon, hxu_rect r, hxu_color col, hxu_color bg) {
    if (!P) P = hxu_path_new();
    R = r;
    switch (icon) {
    case IC_NEW:
        page(c, col);
        seg(c, 8, 7, 8, 12.5f, 1.4f, col);
        seg(c, 5.25f, 9.75f, 10.75f, 9.75f, 1.4f, col);
        break;
    case IC_NEW_DIR:
        mv(1, 3); ln(6, 3); ln(7.5f, 4.8f); ln(15, 4.8f); ln(15, 14); ln(1, 14); hxu_path_close(P);
        stroke(c, 1.3f, col);
        seg(c, 8, 7, 8, 12, 1.4f, col);
        seg(c, 5.5f, 9.5f, 10.5f, 9.5f, 1.4f, col);
        break;
    case IC_FOLDER:
        mv(1, 3); ln(6, 3); ln(7.5f, 4.8f); ln(15, 4.8f); ln(15, 14); ln(1, 14); hxu_path_close(P);
        fill(c, col);
        break;
    case IC_FILE:
        page(c, col);
        break;
    case IC_TRASH:
        seg(c, 2, 3.5f, 14, 3.5f, 1.3f, col);
        mv(6, 3.5f); ln(6, 1.5f); ln(10, 1.5f); ln(10, 3.5f);
        stroke(c, 1.2f, col);
        mv(3.5f, 3.5f); ln(4.5f, 15); ln(11.5f, 15); ln(12.5f, 3.5f);
        stroke(c, 1.3f, col);
        seg(c, 6.5f, 6.5f, 6.8f, 12.5f, 1.1f, col);
        seg(c, 9.5f, 6.5f, 9.2f, 12.5f, 1.1f, col);
        break;
    case IC_OPEN:
        mv(1, 3); ln(6, 3); ln(7.5f, 4.8f); ln(14, 4.8f); ln(14, 6.8f);
        stroke(c, 1.3f, col);
        mv(1, 3); ln(1, 14); ln(12.5f, 14); ln(15, 7); ln(3.6f, 7); ln(1, 14);
        stroke(c, 1.3f, col);
        break;
    case IC_SAVE: floppy(c, 0, 0, 1, col, bg); break;
    case IC_SAVE_ALL:
        floppy(c, 4.5f, 0, 0.72f, col, bg);
        floppy(c, 0, 4.5f, 0.72f, col, bg);
        break;
    case IC_CLOSE:
        page(c, col);
        seg(c, 5.5f, 7.5f, 10.5f, 12.5f, 1.4f, col);
        seg(c, 10.5f, 7.5f, 5.5f, 12.5f, 1.4f, col);
        break;
    case IC_BUILD:                                  /* a hammer */
        seg(c, 2.5f, 14, 9.5f, 7, 2, col);
        mv(6.2f, 4.6f); ln(9.6f, 1.2f); ln(14.8f, 6.4f); ln(11.4f, 9.8f); hxu_path_close(P);
        fill(c, col);
        break;
    case IC_REBUILD: {                              /* round and round */
        float a0 = -0.6f, sweep = 4.6f, a1 = a0 + sweep, rad = 5.2f;
        hxu_path_arc(P, X(8), Y(8.5f), U(rad), a0, sweep);
        stroke(c, 1.5f, col);
        float ex = 8 + rad * cosf(a1), ey = 8.5f + rad * sinf(a1);      /* the arrowhead where it ends, going on round */
        float dx = -sinf(a1), dy = cosf(a1), nx = cosf(a1), ny = sinf(a1);
        mv(ex + dx * 3.2f, ey + dy * 3.2f); ln(ex + nx * 2.6f, ey + ny * 2.6f); ln(ex - nx * 2.6f, ey - ny * 2.6f); hxu_path_close(P);
        fill(c, col);
        break;
    }
    case IC_CLEAN:                                  /* a broom */
        seg(c, 14, 1.5f, 8.5f, 8, 1.6f, col);
        mv(6.4f, 6.4f); ln(10.4f, 10); ln(6.5f, 15); ln(1, 12.3f); hxu_path_close(P);
        fill(c, col);
        break;
    case IC_OPTIONS:                                /* three sliders */
        for (int i = 0; i < 3; i++) {
            float y = 3.5f + 4.5f * (float)i, k = i == 1 ? 10.5f : i == 2 ? 7 : 5;
            seg(c, 1.5f, y, 14.5f, y, 1.3f, col);
            hxu_fill_ellipse(c, (hxu_rect){ X(k - 2), Y(y - 2), U(4), U(4) }, col);
            hxu_fill_ellipse(c, (hxu_rect){ X(k - 1.1f), Y(y - 1.1f), U(2.2f), U(2.2f) }, bg);
        }
        break;
    case IC_TEST:                                   /* a flask */
        seg(c, 5.5f, 1.5f, 10.5f, 1.5f, 1.3f, col);
        mv(6.5f, 1.5f); ln(6.5f, 6); ln(2, 14.5f); ln(14, 14.5f); ln(9.5f, 6); ln(9.5f, 1.5f);
        stroke(c, 1.3f, col);
        mv(4, 10.8f); ln(12, 10.8f); ln(14, 14.5f); ln(2, 14.5f); hxu_path_close(P);
        fill(c, col);
        break;
    case IC_STOP_BUILD:
        hxu_fill(c, (hxu_rect){ X(3.5f), Y(3.5f), U(9), U(9) }, U(1.5f), col);
        break;
    case IC_DEBUG:
        mv(4, 2); ln(14, 8); ln(4, 14); hxu_path_close(P);
        fill(c, col);
        break;
    case IC_PAUSE:
        hxu_fill(c, (hxu_rect){ X(3.5f), Y(2.5f), U(3), U(11) }, U(0.8f), col);
        hxu_fill(c, (hxu_rect){ X(9.5f), Y(2.5f), U(3), U(11) }, U(0.8f), col);
        break;
    case IC_STOP:
        hxu_fill(c, (hxu_rect){ X(3), Y(3), U(10), U(10) }, U(1.5f), col);
        break;
    case IC_OVER:                                   /* round the line */
        hxu_path_arc(P, X(8), Y(9), U(5), 3.14159f, 3.14159f);
        stroke(c, 1.5f, col);
        mv(10.2f, 7.6f); ln(15.4f, 7.6f); ln(12.8f, 11.4f); hxu_path_close(P);
        fill(c, col);
        dot(c, col);
        break;
    case IC_INTO:
        seg(c, 8, 1.5f, 8, 8.5f, 1.5f, col);
        mv(4.6f, 6); ln(11.4f, 6); ln(8, 10); hxu_path_close(P);
        fill(c, col);
        dot(c, col);
        break;
    case IC_OUT:
        seg(c, 8, 10, 8, 3.5f, 1.5f, col);
        mv(4.6f, 5); ln(11.4f, 5); ln(8, 1); hxu_path_close(P);
        fill(c, col);
        dot(c, col);
        break;
    }
}

#undef X
#undef Y
#undef U

/* ---- the commands --------------------------------------------------------------------- */

static void send_key(app *a, uint32_t key, uint16_t mods) {   /* an edit command: as if typed in the editor */
    if (!a->w->cur || !a->w->cur->ok) return;
    hxu_focus(a->code_body);
    hxu_key k = { key, 0, mods, 0 };
    hxu_emit(a->code_body, HXU_EV_KEY_DOWN, &k, sizeof k);
}

static void do_save(app *a) { if (a->w->cur && a->w->cur->ok) doc_save_say(a, a->w->cur); code_changed(a); }
static void do_save_all(app *a) {
    int n = docs_save_all(a);
    if (n >= 0) app_status(a, DIAG_OK, "saved %d file%s", n, n == 1 ? "" : "s");
    a->close_warned = 0;
    code_changed(a);
}
static void do_close(app *a) { if (a->w->cur) doc_close(a, a->w->cur); }
static void do_next_tab(app *a) { tabs_step(a, 1); }
static void do_prev_tab(app *a) { tabs_step(a, -1); }
static int many_open(app *a) { return a->w->ndocs > 1; }
static int many_projects(app *a) { return a->nprojs > 1; }
static void do_next_project(app *a) { project_step(a, 1); }
static void do_prev_project(app *a) { project_step(a, -1); }
static void do_undo(app *a) { send_key(a, 'z', HXU_MOD_CTRL); }
static void do_redo(app *a) { send_key(a, 'y', HXU_MOD_CTRL); }
static void do_cut(app *a) { send_key(a, 'x', HXU_MOD_CTRL); }
static void do_copy(app *a) { send_key(a, 'c', HXU_MOD_CTRL); }
static void do_paste(app *a) { send_key(a, 'v', HXU_MOD_CTRL); }
static void do_select_all(app *a) { send_key(a, 'a', HXU_MOD_CTRL); }
static void do_comment(app *a) { send_key(a, '/', HXU_MOD_CTRL); }
static void do_find(app *a) { find_show(a, 0); }
static void do_replace(app *a) { find_show(a, 1); }
static void do_replace_project(app *a) { find_show_project(a); }
static void do_complete(app *a) { hxu_focus(a->code_body); lang_complete(a, 1); }
static void do_build(app *a) { app_run(a, "build"); }
static void do_rebuild(app *a) { app_run(a, "rebuild"); }
static void do_clean(app *a) { app_run(a, "clean"); }
static void do_test(app *a) { app_run(a, "test"); }
static void do_debug_cfg(app *a) { app_set_config(a, "debug"); }
static void do_release_cfg(app *a) { app_set_config(a, "release"); }
static void do_toggle_cfg(app *a) {                 /* the next config, round */
    const project *p = &a->w->proj;
    int i = 0;
    while (i < p->nconfigs && strcmp(p->configs[i].name, a->w->config)) i++;
    app_set_config(a, p->configs[(i + 1) % p->nconfigs].name);
}
static void do_next_tgt(app *a) {
    const project *p = &a->w->proj;
    if (!p->targets.n) return;
    int i = 0;
    while (i < p->targets.n && (!p->target || strcmp(p->targets.v[i], p->target))) i++;
    char *t = xstrdup(p->targets.v[(i + 1) % p->targets.n]);   /* the list goes with the old project */
    app_set_target(a, t);
    free(t);
}
static void do_keil(app *a) { app_run(a, "keil"); }
static void do_dist(app *a) { app_run(a, "dist"); }
static void do_build_all(app *a) { a->w->all_targets = 1; app_run(a, "build"); if (!a->w->running) a->w->all_targets = 0; }
static void do_pause(app *a) { dbg_pause(&a->w->dbg); }
static void do_stop_debug(app *a) { dbg_stop(&a->w->dbg); }
static void do_over(app *a) { dbg_next(&a->w->dbg); }
static void do_into(app *a) { dbg_step_in(&a->w->dbg); }
static void do_out(app *a) { dbg_step_out(&a->w->dbg); }
static void do_clear_bps(app *a) { dbg_bp_clear(&a->w->dbg); hxu_invalidate(a->code_body); app_status(a, DIAG_NONE, "breakpoints removed"); }
static void do_pane(app *a) { a->w->dbg_shown = !a->w->dbg_shown; app_relayout(a); }

static int has_doc(app *a) { return a->w->cur && a->w->cur->ok; }
static int is_open(app *a) { return a->w->cur != NULL; }
static int has_changes(app *a) { return a->w->cur && a->w->cur->ok && ed_modified(&a->w->cur->ed); }
static int any_changes(app *a) { return docs_modified(a) > 0; }
static int idle(app *a) { return !a->w->running; }
static int building(app *a) { return a->w->running != NULL; }
static int can_debug(app *a) { return a->w->dbg.state == DBG_STOPPED || (!a->w->running && a->w->dbg.state == DBG_OFF); }
static int stopped(app *a) { return a->w->dbg.state == DBG_STOPPED; }
static int prog_running(app *a) { return a->w->dbg.state == DBG_RUNNING; }
static int debugging(app *a) { return a->w->dbg.state != DBG_OFF; }
static int has_bps(app *a) { return a->w->dbg.nbps > 0; }
static int is_debug_cfg(app *a) { return !strcmp(a->w->config, "debug"); }
static int is_release_cfg(app *a) { return !strcmp(a->w->config, "release"); }
static int pane_shown(app *a) { return a->w->dbg_shown; }
static int has_targets(app *a) { return a->w->proj.targets.n > 1; }
static int not_cargo(app *a) { return !a->w->proj.cargo; }
static int idle_c(app *a) { return !a->w->running && !a->w->proj.cargo; }
static int idle_packages(app *a) { return !a->w->running && a->w->proj.npackages > 0; }
static int idle_targets(app *a) { return !a->w->running && a->w->proj.targets.n > 1; }
static const char *debug_label(app *a) { return a->w->dbg.state == DBG_STOPPED ? "Continue" : "Start Debugging"; }

enum { NOBIND = 0, BIND = 1 };
#define C HXU_MOD_CTRL
#define S HXU_MOD_SHIFT
#define A HXU_MOD_ALT
#define F(n) (HXU_KEY_F1 + (n) - 1)

typedef struct cmd {
    const char *id, *label, *keys;
    int         icon;
    int         bind;                 /* the shortcut runs it from anywhere; else it's only shown */
    uint32_t    key;
    uint16_t    mods;
    void      (*run)(app *);
    int       (*live)(app *);         /* NULL: always */
    int       (*checked)(app *);      /* NULL: no tick */
    const char *(*says)(app *);       /* NULL: label */
} cmd;

static const cmd CMDS[] = {
    { "new", "New File...", "Ctrl+N", IC_NEW, BIND, 'n', C, dialog_new_file, NULL, NULL, NULL },
    { "new_dir", "New Folder...", "Ctrl+Shift+N", IC_NEW_DIR, BIND, 'n', C | S, dialog_new_folder, NULL, NULL, NULL },
    { "open", "Open File...", "Ctrl+O", IC_OPEN, BIND, 'o', C, dialog_open_file, NULL, NULL, NULL },
    { "goto", "Go to File in Project...", "Ctrl+P", 0, BIND, 'p', C, dialog_quick_open, NULL, NULL, NULL },
    { "save", "Save", "Ctrl+S", IC_SAVE, BIND, 's', C, do_save, has_changes, NULL, NULL },
    { "save_all", "Save All", "Ctrl+Shift+S", IC_SAVE_ALL, BIND, 's', C | S, do_save_all, any_changes, NULL, NULL },
    { "close", "Close File", "Ctrl+W", IC_CLOSE, BIND, 'w', C, do_close, is_open, NULL, NULL },
    { "close_all", "Close All Files", "Ctrl+Shift+W", 0, BIND, 'w', C | S, tabs_close_all, is_open, NULL, NULL },
    { "next_tab", "Next Tab", "Ctrl+Tab", 0, BIND, HXU_KEY_TAB, C, do_next_tab, many_open, NULL, NULL },
    { "prev_tab", "Previous Tab", "Ctrl+Shift+Tab", 0, BIND, HXU_KEY_TAB, C | S, do_prev_tab, many_open, NULL, NULL },
    { "next_tab2", NULL, NULL, 0, BIND, HXU_KEY_PAGE_DOWN, C, do_next_tab, many_open, NULL, NULL },
    { "prev_tab2", NULL, NULL, 0, BIND, HXU_KEY_PAGE_UP, C, do_prev_tab, many_open, NULL, NULL },
    { "trash", "Move File to Trash...", NULL, 0, NOBIND, 0, 0, dialog_trash_file, has_doc, NULL, NULL },
    { "open_project", "Open Project...", "Ctrl+Shift+O", 0, BIND, 'o', C | S, project_open_dialog, NULL, NULL, NULL },
    { "close_project", "Close Project", NULL, 0, NOBIND, 0, 0, project_close_shown, many_projects, NULL, NULL },
    { "next_project", "Next Project", "Ctrl+Shift+PageDown", 0, BIND, HXU_KEY_PAGE_DOWN, C | S, do_next_project, many_projects, NULL, NULL },
    { "prev_project", "Previous Project", "Ctrl+Shift+PageUp", 0, BIND, HXU_KEY_PAGE_UP, C | S, do_prev_project, many_projects, NULL, NULL },
    { "quit", "Quit", "Ctrl+Q", 0, BIND, 'q', C, app_quit, NULL, NULL, NULL },

    { "undo", "Undo", "Ctrl+Z", 0, NOBIND, 0, 0, do_undo, has_doc, NULL, NULL },
    { "redo", "Redo", "Ctrl+Y", 0, NOBIND, 0, 0, do_redo, has_doc, NULL, NULL },
    { "cut", "Cut", "Ctrl+X", 0, NOBIND, 0, 0, do_cut, has_doc, NULL, NULL },
    { "copy", "Copy", "Ctrl+C", 0, NOBIND, 0, 0, do_copy, has_doc, NULL, NULL },
    { "paste", "Paste", "Ctrl+V", 0, NOBIND, 0, 0, do_paste, has_doc, NULL, NULL },
    { "select_all", "Select All", "Ctrl+A", 0, NOBIND, 0, 0, do_select_all, has_doc, NULL, NULL },
    { "comment", "Comment Lines", "Ctrl+/", 0, NOBIND, 0, 0, do_comment, has_doc, NULL, NULL },
    { "find", "Find...", "Ctrl+F", 0, BIND, 'f', C, do_find, has_doc, NULL, NULL },
    { "replace", "Replace...", "Ctrl+H", 0, BIND, 'h', C, do_replace, has_doc, NULL, NULL },
    { "search", "Find in Project", "Ctrl+Shift+F", 0, BIND, 'f', C | S, project_search, NULL, NULL, NULL },
    { "repl_proj", "Replace in Project...", "Ctrl+Shift+H", 0, BIND, 'h', C | S, do_replace_project, NULL, NULL, NULL },
    { "undo_repl", "Undo Replace in Project", NULL, 0, NOBIND, 0, 0, replace_undo, replace_undo_live, NULL, NULL },
    { "complete", "Complete", "Ctrl+Space", 0, NOBIND, 0, 0, do_complete, has_doc, NULL, NULL },
    { "def", "Go to Definition", "F12", 0, BIND, F(12), 0, nav_goto_def, has_doc, NULL, NULL },
    { "decl", "Go to Declaration", "Ctrl+F12", 0, BIND, F(12), C, nav_goto_decl, has_doc, NULL, NULL },
    { "refs", "Find References", "Shift+F12", 0, BIND, F(12), S, nav_refs, has_doc, NULL, NULL },
    { "rename", "Rename Symbol...", "F2", 0, BIND, F(2), 0, nav_rename, has_doc, NULL, NULL },
    { "back", "Go Back", "Alt+Left", 0, BIND, HXU_KEY_LEFT, A, lang_go_back, NULL, NULL, NULL },

    { "build", "Build", "Ctrl+B", IC_BUILD, BIND, 'b', C, do_build, idle, NULL, NULL },
    { "rebuild", "Rebuild", "Ctrl+Shift+B", IC_REBUILD, BIND, 'b', C | S, do_rebuild, idle, NULL, NULL },
    { "clean", "Clean", NULL, IC_CLEAN, NOBIND, 0, 0, do_clean, idle, NULL, NULL },
    { "test", "Run Tests", "Ctrl+T", IC_TEST, BIND, 't', C, do_test, idle, NULL, NULL },
    { "stop_build", "Stop Build", "Esc", IC_STOP_BUILD, NOBIND, 0, 0, app_stop, building, NULL, NULL },
    { "cfg_debug", "Debug Configuration", NULL, 0, NOBIND, 0, 0, do_debug_cfg, NULL, is_debug_cfg, NULL },
    { "cfg_release", "Release Configuration", NULL, 0, NOBIND, 0, 0, do_release_cfg, NULL, is_release_cfg, NULL },
    { "cfg_toggle", "Next Configuration", "Ctrl+R", 0, BIND, 'r', C, do_toggle_cfg, NULL, NULL, NULL },
    { "tgt_next", "Next Target", "Ctrl+Shift+R", 0, BIND, 'r', C | S, do_next_tgt, has_targets, NULL, NULL },
    { "build_all", "Build All Targets", NULL, 0, NOBIND, 0, 0, do_build_all, idle_targets, NULL, NULL },
    { "options", "Build Options...", "Alt+F7", IC_OPTIONS, BIND, F(7), A, options_open, not_cargo, NULL, NULL },
    { "dist", "Make Packages", NULL, 0, NOBIND, 0, 0, do_dist, idle_packages, NULL, NULL },
    { "keil", "Export Keil \xc2\xb5Vision Project", NULL, 0, NOBIND, 0, 0, do_keil, idle_c, NULL, NULL },

    { "debug", "Start Debugging", "F5", IC_DEBUG, BIND, F(5), 0, debug_continue_or_start, can_debug, NULL, debug_label },
    { "pause", "Pause", "F6", IC_PAUSE, BIND, F(6), 0, do_pause, prog_running, NULL, NULL },
    { "stop_debug", "Stop Debugging", "Shift+F5", IC_STOP, BIND, F(5), S, do_stop_debug, debugging, NULL, NULL },
    { "over", "Step Over", "F10", IC_OVER, BIND, F(10), 0, do_over, stopped, NULL, NULL },
    { "into", "Step Into", "F11", IC_INTO, BIND, F(11), 0, do_into, stopped, NULL, NULL },
    { "out", "Step Out", "Shift+F11", IC_OUT, BIND, F(11), S, do_out, stopped, NULL, NULL },
    { "bp", "Toggle Breakpoint", "F9", 0, BIND, F(9), 0, debug_toggle_bp, has_doc, NULL, NULL },
    { "watch", "Watch Name at Caret", "Shift+F9", 0, BIND, F(9), S, debug_add_watch_at_caret, has_doc, NULL, NULL },
    { "clear_bps", "Remove All Breakpoints", NULL, 0, NOBIND, 0, 0, do_clear_bps, has_bps, NULL, NULL },
    { "pane", "Show Debug Pane", NULL, 0, NOBIND, 0, 0, do_pane, NULL, pane_shown, NULL },
};
#define NCMDS ((int)(sizeof CMDS / sizeof CMDS[0]))

#undef C
#undef S
#undef A
#undef F

static const cmd *cmd_by_id(const char *id) {
    for (int i = 0; i < NCMDS; i++) if (!strcmp(CMDS[i].id, id)) return &CMDS[i];
    return NULL;
}

static int cmd_live(app *a, const cmd *c) { return !c->live || c->live(a); }
static const char *cmd_says(app *a, const cmd *c) { return c->says ? c->says(a) : c->label; }

int chrome_key(app *a, const hxu_key *k) {
    uint16_t mods = k->mods & (HXU_MOD_CTRL | HXU_MOD_SHIFT | HXU_MOD_ALT);
    if (mods == HXU_MOD_ALT) {                        /* Alt+F, E, B, D: the menus */
        static const char letters[] = "febd";
        const char *at = k->key < 128 ? strchr(letters, (int)k->key) : NULL;
        if (at && k->key) { menu_bar_open(a, (int)(at - letters)); return 1; }
    }
    for (int i = 0; i < NCMDS; i++) {
        const cmd *c = &CMDS[i];
        if (!c->bind || c->key != k->key || c->mods != mods) continue;
        if (cmd_live(a, c)) c->run(a);
        chrome_refresh(a);
        return 1;
    }
    return 0;
}

/* ---- popup menus ------------------------------------------------------------------------ */

static const char *const BAR[] = { "File", "Edit", "Build", "Debug" };
#define NBAR 4
static const char *const MENUS[NBAR][32] = {
    { "new", "new_dir", "-", "open", "goto", "-", "save", "save_all", "-", "next_tab", "prev_tab", "-", "close", "close_all", "trash", "-", "open_project", "close_project", "next_project", "prev_project", "-", "quit", NULL },
    { "undo", "redo", "-", "cut", "copy", "paste", "select_all", "-", "comment", "complete", "-", "find", "replace", "search", "repl_proj", "undo_repl", "-", "def", "decl", "refs", "rename", "back", NULL },
    { "build", "rebuild", "clean", "build_all", "-", "test", "-", "stop_build", "-", "cfg_toggle", "tgt_next", "-", "options", "-", "dist", "keil", NULL },
    { "debug", "pause", "stop_debug", "-", "over", "into", "out", "-", "bp", "watch", "clear_bps", "-", "pane", NULL },
};

static void run_cmd(app *a, void *arg) { ((const cmd *)arg)->run(a); }

static hxu_unit bar_x(app *a, int i) {               /* where title i starts */
    hxu_unit x = HXU_DP(6);
    for (int j = 0; j < i; j++) x += text_width(a->sans, a->fs, BAR[j]) + HXU_DP(20);
    return x;
}

static int bar_at(app *a, hxu_unit x, hxu_unit y) {
    if (y < 0 || y >= MENUBAR_H) return -1;
    for (int i = 0; i < NBAR; i++)
        if (x >= bar_x(a, i) && x < bar_x(a, i + 1)) return i;
    return -1;
}

static int selectable(app *a, int i) { return i >= 0 && i < a->nmitems && !a->mitems[i].sep && a->mitems[i].live; }
static hxu_unit row_top(app *a, int i) {
    hxu_unit y = HXU_DP(4);
    for (int j = 0; j < i; j++) y += a->mitems[j].sep ? SEP_H : MI_H;
    return y;
}

static int menu_row_at(app *a, hxu_unit y) {
    for (int i = 0; i < a->nmitems; i++) {
        hxu_unit t = row_top(a, i), h = a->mitems[i].sep ? SEP_H : MI_H;
        if (y >= t && y < t + h) return i;
    }
    return -1;
}

static void menu_free_items(app *a) {
    for (int i = 0; i < a->nmitems; i++) free(a->mitems[i].label);
    free(a->mitems);
    a->mitems = NULL;
    a->nmitems = 0;
}

void menu_close(app *a) {
    if (!a->menu_open) return;
    a->menu_open = 0;
    a->menu_bar = -1;
    hxu_set_flags(a->scrim, HXU_HIDDEN, 0);
    menu_free_items(a);
    hxu_focus(a->menu_prev_focus ? a->menu_prev_focus : a->code_body);
    hxu_invalidate(a->menubar);
}

static void menu_show(app *a, hxu_unit x, hxu_unit y) {
    hxu_unit w = HXU_DP(180), kw = 0;
    for (int i = 0; i < a->nmitems; i++) {
        if (a->mitems[i].sep) continue;
        hxu_unit lw = text_width(a->sans, a->fs, a->mitems[i].label);
        if (lw + HXU_DP(60) > w) w = lw + HXU_DP(60);
        if (a->mitems[i].keys) { hxu_unit k = text_width(a->sans, HXU_DP(12), a->mitems[i].keys); if (k > kw) kw = k; }
    }
    w += kw;
    hxu_unit h = row_top(a, a->nmitems) + HXU_DP(4);
    hxu_rect root = hxu_bounds(hxu_root(a->ui));
    if (x + w > root.w) x = root.w - w;
    if (y + h > root.h) y = root.h - h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    hxu_set_anchor(a->menu_pop, HXU_PIN(0, 0), x, y, x + w, y + h);
    if (!a->menu_open) a->menu_prev_focus = hxu_focused(a->ui);
    a->menu_open = 1;
    a->menu_sel = -1;
    hxu_set_flags(a->scrim, 0, HXU_HIDDEN);
    hxu_raise(a->scrim);
    hxu_focus(a->menu_pop);
    hxu_invalidate(a->menu_pop);
    hxu_invalidate(a->menubar);
    tip_hide(a);
}

void menu_popup(app *a, hxu_unit gx, hxu_unit gy, const mitem *items, int n) {
    menu_free_items(a);
    a->mitems = xmalloc(sizeof *a->mitems * (size_t)(n ? n : 1));
    for (int i = 0; i < n; i++) { a->mitems[i] = items[i]; a->mitems[i].label = xstrdup(items[i].label ? items[i].label : ""); }
    a->nmitems = n;
    a->menu_bar = -1;
    menu_show(a, gx, gy);
}

static void add_cmd_item(mitem *m, int *n, app *a, const cmd *c) {
    m[*n] = (mitem){ (char *)cmd_says(a, c), c->keys, c->checked ? c->checked(a) : -1, cmd_live(a, c), 0, run_cmd, (void *)c };
    (*n)++;
}

void menu_popup_cmds(app *a, hxu_unit gx, hxu_unit gy, const char *const *ids) {
    mitem m[32];
    int n = 0;
    for (int j = 0; ids[j] && n < 32; j++) {
        if (!strcmp(ids[j], "-")) m[n++] = (mitem){ NULL, NULL, -1, 0, 1, NULL, NULL };
        else add_cmd_item(m, &n, a, cmd_by_id(ids[j]));
    }
    menu_popup(a, gx, gy, m, n);
}

void menu_bar_open(app *a, int i) {
    mitem m[32];
    int n = 0;
    for (int j = 0; MENUS[i][j]; j++) {
        if (!strcmp(MENUS[i][j], "-")) m[n++] = (mitem){ NULL, NULL, -1, 0, 1, NULL, NULL };
        else add_cmd_item(m, &n, a, cmd_by_id(MENUS[i][j]));
    }
    menu_popup(a, bar_x(a, i) - HXU_DP(4), MENUBAR_H, m, n);
    a->menu_bar = i;
    hxu_invalidate(a->menubar);
}

static void menu_run(app *a, int i) {
    if (!selectable(a, i)) return;
    mitem m = a->mitems[i];
    menu_close(a);
    if (m.run) m.run(a, m.arg);
    chrome_refresh(a);
}

static void menu_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, HXU_DP(6), 0xFF313337u);
    hxu_stroke(c, b, HXU_DP(6), HXU_DP(1), 0xFF45474Cu);
    for (int i = 0; i < a->nmitems; i++) {
        const mitem *m = &a->mitems[i];
        hxu_unit y = row_top(a, i);
        if (m->sep) { hxu_fill(c, (hxu_rect){ HXU_DP(8), y + SEP_H / 2, b.w - HXU_DP(16), HXU_DP(1) }, 0, C_LINE); continue; }
        if (i == a->menu_sel && m->live) hxu_fill(c, (hxu_rect){ HXU_DP(4), y, b.w - HXU_DP(8), MI_H }, HXU_DP(4), C_SEL);
        hxu_unit base = y + (MI_H + a->ascent) / 2 - HXU_DP(1);
        hxu_color col = m->live ? C_TEXT : C_FAINT;
        if (m->check == 1) hxu_fill_ellipse(c, (hxu_rect){ HXU_DP(11), y + MI_H / 2 - HXU_DP(3), HXU_DP(6), HXU_DP(6) }, C_ACCENT);
        hxu_draw_text(c, a->sans, a->fs, HXU_DP(26), base, m->label, -1, col);
        if (m->keys) {
            hxu_unit kw = text_width(a->sans, HXU_DP(12), m->keys);
            hxu_draw_text(c, a->sans, HXU_DP(12), b.w - kw - HXU_DP(14), base, m->keys, -1, C_FAINT);
        }
    }
}

static void menu_step(app *a, int dir) {
    for (int k = 0, i = a->menu_sel; k < a->nmitems; k++) {
        i = (i + dir + a->nmitems) % a->nmitems;
        if (i < 0) i = dir > 0 ? 0 : a->nmitems - 1;
        if (selectable(a, i)) { a->menu_sel = i; break; }
    }
    hxu_invalidate(a->menu_pop);
}

static int menu_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: {
        hxu_pointer *p = e->data;
        int i = menu_row_at(a, p->y);
        if (i != a->menu_sel) { a->menu_sel = i; hxu_invalidate(s); }
        return 1;
    }
    case HXU_EV_LEAVE: a->menu_sel = -1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: return 1;
    case HXU_EV_POINTER_UP: { hxu_pointer *p = e->data; menu_run(a, menu_row_at(a, p->y)); return 1; }
    case HXU_EV_KEY_DOWN: {
        hxu_key *k = e->data;
        switch (k->key) {
        case HXU_KEY_UP: menu_step(a, -1); return 1;
        case HXU_KEY_DOWN: menu_step(a, 1); return 1;
        case HXU_KEY_ENTER: case HXU_KEY_SPACE: menu_run(a, a->menu_sel); return 1;
        case HXU_KEY_ESCAPE: menu_close(a); return 1;
        case HXU_KEY_LEFT: case HXU_KEY_RIGHT:
            if (a->menu_bar >= 0) menu_bar_open(a, (a->menu_bar + (k->key == HXU_KEY_RIGHT ? 1 : NBAR - 1)) % NBAR);
            return 1;
        }
        return 1;                                    /* the menu has the keys while it's open */
    }
    case HXU_EV_TEXT: return 1;
    }
    return 0;
}

static int scrim_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: {                     /* along the menu bar: that menu */
        int i = a->menu_bar >= 0 ? bar_at(a, p->gx, p->gy) : -1;
        if (i >= 0 && i != a->menu_bar) menu_bar_open(a, i);
        return 1;
    }
    case HXU_EV_POINTER_DOWN: {
        int i = a->menu_bar >= 0 ? bar_at(a, p->gx, p->gy) : -1;
        if (i >= 0 && i != a->menu_bar) menu_bar_open(a, i);
        else menu_close(a);
        return 1;
    }
    case HXU_EV_WHEEL: case HXU_EV_POINTER_UP: return 1;
    }
    return 0;
}

/* ---- the menu bar --------------------------------------------------------------------------- */

static void menubar_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    for (int i = 0; i < NBAR; i++) {
        hxu_unit x = bar_x(a, i), w = text_width(a->sans, a->fs, BAR[i]);
        if (i == a->menu_bar || (i == a->bar_hover && !a->menu_open))
            hxu_fill(c, (hxu_rect){ x - HXU_DP(4), HXU_DP(3), w + HXU_DP(12), b.h - HXU_DP(6) }, HXU_DP(4), i == a->menu_bar ? C_SEL : C_HOVER);
        hxu_draw_text(c, a->sans, a->fs, x + HXU_DP(2), (b.h + a->ascent) / 2 - HXU_DP(1), BAR[i], -1, C_TEXT);
    }

}

static int menubar_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: { int i = bar_at(a, p->x, p->y); if (i != a->bar_hover) { a->bar_hover = i; hxu_invalidate(s); } return 1; }
    case HXU_EV_LEAVE: a->bar_hover = -1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: { int i = bar_at(a, p->x, p->y); if (i >= 0) menu_bar_open(a, i); return 1; }
    }
    return 0;
}

/* ---- the toolbar ------------------------------------------------------------------------------ */

static const char *const TOOLS[] = {
    "new", "new_dir", "open", "save", "save_all", "close", "|",
    "build", "rebuild", "clean", "test", "stop_build", "cfg", "tgt", "options", "|",
    "debug", "pause", "stop_debug", "over", "into", "out",
};
#define NTOOLS ((int)(sizeof TOOLS / sizeof TOOLS[0]))

typedef struct { app *a; const cmd *c; int hover, down; } tbtn;
static tbtn BTNS[NTOOLS];

static hxu_color icon_color(const cmd *c, int live) {
    if (!live) return 0xFF55585Eu;
    switch (c->icon) {
    case IC_DEBUG: return C_OK;
    case IC_STOP: case IC_STOP_BUILD: return C_ERROR;
    case IC_OVER: case IC_INTO: case IC_OUT: case IC_PAUSE: return 0xFF7FB2F5u;
    }
    return 0xFFCDD0D5u;
}

static void tbtn_draw(hxu_surface *s, hxu_canvas *c) {
    tbtn *t = hxu_user(s);
    app *a = t->a;
    hxu_rect r = hxu_bounds(s);
    int live = cmd_live(a, t->c);
    hxu_color bg = t->down && live ? C_SEL : t->hover && live ? C_HOVER : C_PANEL;
    hxu_fill(c, r, HXU_DP(5), bg);
    hxu_unit sz = HXU_DP(16);
    icon_draw(c, t->c->icon, (hxu_rect){ (r.w - sz) / 2, (r.h - sz) / 2, sz, sz }, icon_color(t->c, live), bg);
}

static int tbtn_on(hxu_surface *s, hxu_event *e) {
    tbtn *t = hxu_user(s);
    app *a = t->a;
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_ENTER:
        t->hover = 1;
        a->tip_for = s;
        a->tip_due = hxu_time_us(a->ui) + TIP_US;
        hxu_wake_at(a->ui, a->tip_due);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_LEAVE: t->hover = 0; tip_hide(a); hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: t->down = 1; tip_hide(a); hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_UP: {
        hxu_rect r = hxu_bounds(s);
        int inside = p->x >= 0 && p->y >= 0 && p->x < r.w && p->y < r.h;
        t->down = 0;
        if (inside && cmd_live(a, t->c)) t->c->run(a);
        chrome_refresh(a);
        return 1;
    }
    }
    return 0;
}

/* the configuration and the target (variant): dropdowns */
static void dropdown_draw(app *a, hxu_surface *s, hxu_canvas *c, const char *text, int hover) {
    hxu_rect r = hxu_bounds(s);
    hxu_fill(c, r, HXU_DP(5), hover ? C_HOVER : C_BG);
    hxu_stroke(c, r, HXU_DP(5), HXU_DP(1), C_LINE);
    hxu_draw_text(c, a->sans, a->fs, HXU_DP(10), (r.h + a->ascent) / 2 - HXU_DP(1), text, -1, C_ACCENT);
    hxu_unit cx = r.w - HXU_DP(13), cy = r.h / 2;
    hxu_line(c, cx - HXU_DP(4), cy - HXU_DP(2), cx, cy + HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
    hxu_line(c, cx, cy + HXU_DP(2), cx + HXU_DP(4), cy - HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
}

static void cfg_draw(hxu_surface *s, hxu_canvas *c) { app *a = hxu_user(s); dropdown_draw(a, s, c, a->w->config, a->cfg_hover); }
static void tgt_draw(hxu_surface *s, hxu_canvas *c) { app *a = hxu_user(s); dropdown_draw(a, s, c, a->w->proj.target ? a->w->proj.target : "", a->tgt_hover); }

static void pick_cfg(app *a, void *arg) {
    int i = (int)(intptr_t)arg;
    if (i < a->w->proj.nconfigs) app_set_config(a, a->w->proj.configs[i].name);
}

static void pick_tgt(app *a, void *arg) {
    int i = (int)(intptr_t)arg;
    if (i >= a->w->proj.targets.n) return;
    char *t = xstrdup(a->w->proj.targets.v[i]);
    app_set_target(a, t);
    free(t);
}

static void pick_build_all(app *a, void *arg) { (void)arg; do_build_all(a); }

static int dropdown_on(hxu_surface *s, hxu_event *e, int *hover, int targets) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    switch (e->type) {
    case HXU_EV_ENTER: *hover = 1; hxu_invalidate(s); return 1;
    case HXU_EV_LEAVE: *hover = 0; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        const project *p = &a->w->proj;
        int count = targets ? p->targets.n : p->nconfigs;
        mitem *m = xmalloc(sizeof *m * (size_t)(count + 2));
        int n = 0;
        for (int i = 0; i < count; i++) {
            const char *name = targets ? p->targets.v[i] : p->configs[i].name;
            int on = targets ? p->target && !strcmp(p->target, name) : !strcmp(a->w->config, name);
            m[n++] = (mitem){ (char *)name, NULL, on, 1, 0, targets ? pick_tgt : pick_cfg, (void *)(intptr_t)i };
        }
        if (targets) {
            m[n++] = (mitem){ NULL, NULL, -1, 0, 1, NULL, NULL };
            m[n++] = (mitem){ "Build All Targets", NULL, -1, !a->w->running, 0, pick_build_all, NULL };
        }
        hxu_rect r = hxu_layout_rect(s);
        menu_popup(a, r.x, TOOLBAR_Y + r.y + r.h + HXU_DP(2), m, n);
        free(m);
        return 1;
    }
    }
    return 0;
}

static int cfg_on(hxu_surface *s, hxu_event *e) { app *a = hxu_user(s); return dropdown_on(s, e, &a->cfg_hover, 0); }
static int tgt_on(hxu_surface *s, hxu_event *e) { app *a = hxu_user(s); return dropdown_on(s, e, &a->tgt_hover, 1); }

/* how wide a dropdown is for the longest of its names */
static hxu_unit dropdown_w(app *a, int targets) {
    const project *p = &a->w->proj;
    hxu_unit w = text_width(a->sans, a->fs, "release");
    int count = targets ? p->targets.n : p->nconfigs;
    for (int i = 0; i < count; i++) {
        hxu_unit t = text_width(a->sans, a->fs, targets ? p->targets.v[i] : p->configs[i].name);
        if (t > w) w = t;
    }
    if (w > HXU_DP(160)) w = HXU_DP(160);
    return w + HXU_DP(36);
}

/* Where each tool goes; again when the dropdowns' widths change (another project, another target). */
static void toolbar_layout(app *a) {
    hxu_unit cw = dropdown_w(a, 0), tw = a->w->proj.targets.n ? dropdown_w(a, 1) : 0;
    if (cw == a->laid_cfg_w && tw == a->laid_tgt_w) return;
    a->laid_cfg_w = cw;
    a->laid_tgt_w = tw;
    hxu_unit x = HXU_DP(6), top = (TOOLBAR_H - BTN_H) / 2;
    int t = 0;
    a->nseps = 0;
    for (int i = 0; i < NTOOLS; i++) {
        if (!strcmp(TOOLS[i], "|")) {
            x += HXU_DP(5);
            a->seps[a->nseps++] = x;
            x += HXU_DP(6);
            continue;
        }
        if (!strcmp(TOOLS[i], "cfg") || !strcmp(TOOLS[i], "tgt")) {
            int tg = TOOLS[i][0] == 't';
            hxu_surface *d = tg ? a->tgt_btn : a->cfg_btn;
            hxu_unit w = tg ? tw : cw;
            hxu_set_flags(d, w ? 0 : HXU_HIDDEN, w ? HXU_HIDDEN : 0);
            if (!w) continue;
            x += HXU_DP(4);
            hxu_set_anchor(d, HXU_PIN(0, 0), x, top, x + w, top + BTN_H);
            x += w + HXU_DP(2);
            continue;
        }
        hxu_set_anchor(a->tools[t++], HXU_PIN(0, 0), x, top, x + BTN_W, top + BTN_H);
        x += BTN_W + HXU_DP(2);
    }
    hxu_invalidate(a->toolbar);
}

static void toolbar_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    for (int i = 0; i < a->nseps; i++)
        hxu_fill(c, (hxu_rect){ a->seps[i], HXU_DP(8), HXU_DP(1), b.h - HXU_DP(16) }, 0, C_LINE);
}

void chrome_refresh(app *a) {
    if (!a->toolbar) return;
    toolbar_layout(a);
    if (a->cfg_btn) hxu_invalidate(a->cfg_btn);
    if (a->tgt_btn) hxu_invalidate(a->tgt_btn);
    hxu_invalidate(a->toolbar);
    for (int i = 0; i < a->ntools; i++) hxu_invalidate(a->tools[i]);
    hxu_invalidate(a->menubar);
}

/* ---- tooltips ------------------------------------------------------------------------------ */

static void tip_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, HXU_DP(4), 0xFF3C3F44u);
    hxu_stroke(c, b, HXU_DP(4), HXU_DP(1), 0xFF50535Au);
    hxu_draw_text(c, a->sans, HXU_DP(12), HXU_DP(8), (b.h + a->ascent) / 2 - HXU_DP(1), a->tip_text, -1, C_TEXT);
}

void tip_hide(app *a) {
    a->tip_due = 0;
    a->tip_for = NULL;
    if (a->tip) hxu_set_flags(a->tip, HXU_HIDDEN, 0);
}

void chrome_tick(app *a, uint64_t now) {
    if (!a->tip_due) return;
    if (now < a->tip_due) { hxu_wake_at(a->ui, a->tip_due); return; }
    a->tip_due = 0;
    if (!a->tip_for || a->menu_open) return;
    const char *label = NULL, *keys = NULL;
    for (int i = 0; i < a->ntools; i++)
        if (a->tools[i] == a->tip_for && BTNS[i].c) { label = cmd_says(a, BTNS[i].c); keys = BTNS[i].c->keys; }
    if (!label) return;
    snprintf(a->tip_text, sizeof a->tip_text, "%s%s%s%s", label, keys ? "  (" : "", keys ? keys : "", keys ? ")" : "");
    hxu_rect r = hxu_layout_rect(a->tip_for);
    hxu_unit w = text_width(a->sans, HXU_DP(12), a->tip_text) + HXU_DP(16), h = HXU_DP(24);
    hxu_unit x = r.x, y = TOOLBAR_Y + r.y + r.h + HXU_DP(4);
    hxu_rect root = hxu_bounds(hxu_root(a->ui));
    if (x + w > root.w - HXU_DP(4)) x = root.w - HXU_DP(4) - w;
    hxu_set_anchor(a->tip, HXU_PIN(0, 0), x, y, x + w, y + h);
    hxu_set_flags(a->tip, 0, HXU_HIDDEN);
    hxu_raise(a->tip);
    hxu_invalidate(a->tip);
}

/* ---- building it ------------------------------------------------------------------------------ */

void chrome_build(app *a) {
    hxu_surface *root = hxu_root(a->ui);
    a->bar_hover = -1;
    a->menu_bar = -1;
    a->menubar = hxu_surface_new(root, &(hxu_surface_desc){ .name = "menubar",
        .anchor = { 0, 0, 65536, 0 }, .b = MENUBAR_H, .draw = menubar_draw, .on = menubar_on, .user = a });
    a->toolbar = hxu_surface_new(root, &(hxu_surface_desc){ .name = "toolbar",
        .anchor = { 0, 0, 65536, 0 }, .t = TOOLBAR_Y, .b = TOOLBAR_Y + TOOLBAR_H, .draw = toolbar_draw, .user = a });
    a->ntools = 0;
    for (int i = 0; i < NTOOLS; i++) {
        if (!strcmp(TOOLS[i], "|")) continue;
        if (!strcmp(TOOLS[i], "cfg")) {
            a->cfg_btn = hxu_surface_new(a->toolbar, &(hxu_surface_desc){ .name = "config", .anchor = HXU_PIN(0, 0),
                .draw = cfg_draw, .on = cfg_on, .user = a });
            continue;
        }
        if (!strcmp(TOOLS[i], "tgt")) {
            a->tgt_btn = hxu_surface_new(a->toolbar, &(hxu_surface_desc){ .name = "target", .anchor = HXU_PIN(0, 0),
                .draw = tgt_draw, .on = tgt_on, .user = a });
            continue;
        }
        tbtn *t = &BTNS[a->ntools];
        *t = (tbtn){ a, cmd_by_id(TOOLS[i]), 0, 0 };
        a->tools[a->ntools++] = hxu_surface_new(a->toolbar, &(hxu_surface_desc){ .name = TOOLS[i], .anchor = HXU_PIN(0, 0),
            .draw = tbtn_draw, .on = tbtn_on, .user = t });
    }
    a->laid_cfg_w = a->laid_tgt_w = -1;
    toolbar_layout(a);
    a->scrim = hxu_surface_new(root, &(hxu_surface_desc){ .name = "menus", .anchor = HXU_STRETCH,
        .flags = HXU_HIDDEN, .on = scrim_on, .user = a });
    a->menu_pop = hxu_surface_new(a->scrim, &(hxu_surface_desc){ .name = "menu", .anchor = HXU_PIN(0, 0),
        .flags = HXU_FOCUSABLE, .draw = menu_draw, .on = menu_on, .user = a });
    a->tip = hxu_surface_new(root, &(hxu_surface_desc){ .name = "tip", .anchor = HXU_PIN(0, 0),
        .flags = HXU_HIDDEN | HXU_PASS, .draw = tip_draw, .user = a });
}

void chrome_free(app *a) {
    menu_free_items(a);
    if (P) { hxu_path_free(P); P = NULL; }
}
