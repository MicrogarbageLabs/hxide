/* browser.c -- the file browser under the project explorer, and the right-click
 * menu both of them share.
 *
 * The browser shows what's on disk, from a root folder (the project's at
 * first; the arrow in its header goes up a level). Folders are read when
 * they're opened, and again after anything hxide does to the files. Click a
 * file to open it; drag a file or folder onto a folder to move it there.
 *
 * The menu: open, new file or folder there, cut, copy and paste, rename, move
 * to the trash, copy the path, and include in or leave out of the build. Open
 * files follow when what they're in is moved or renamed.
 */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ui.h"
#include "fileops.h"
#include "hilite.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define PAD    HXU_DP(8)
#define INDENT HXU_DP(14)

typedef struct bnode {
    char  *name, *path;                 /* path: absolute */
    int    is_dir, expanded, loaded, depth;
    struct bnode **kids;
    int    nkids;
} bnode;

/* ---- the tree on disk ---------------------------------------------------------------------- */

static bnode *bnode_new(const char *name, const char *path, int is_dir, int depth) {
    bnode *n = xmalloc(sizeof *n);
    memset(n, 0, sizeof *n);
    n->name = xstrdup(name);
    n->path = xstrdup(path);
    n->is_dir = is_dir;
    n->depth = depth;
    return n;
}

static void bnode_free(bnode *n) {
    if (!n) return;
    for (int i = 0; i < n->nkids; i++) bnode_free(n->kids[i]);
    free(n->kids); free(n->name); free(n->path); free(n);
}

static int bnode_cmp(const void *x, const void *y) {
    const bnode *a = *(bnode *const *)x, *b = *(bnode *const *)y;
    if (a->is_dir != b->is_dir) return b->is_dir - a->is_dir;
    int c = strcasecmp(a->name, b->name);
    return c ? c : strcmp(a->name, b->name);
}

static void load(app *a, bnode *n, const strv *open) {
    for (int i = 0; i < n->nkids; i++) bnode_free(n->kids[i]);
    free(n->kids);
    n->kids = NULL;
    n->nkids = 0;
    n->loaded = 1;
    DIR *d = opendir(n->path);
    if (!d) return;
    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (e->d_name[0] == '.' && !a->w->bro_hidden) continue;
        char *full = strcmp(n->path, "/") ? xprintf("%s/%s", n->path, e->d_name) : xprintf("/%s", e->d_name);
        struct stat st;
        int dir = !stat(full, &st) && S_ISDIR(st.st_mode);
        if (n->nkids == cap) { cap = cap ? cap * 2 : 16; n->kids = xrealloc(n->kids, sizeof *n->kids * (size_t)cap); }
        n->kids[n->nkids++] = bnode_new(e->d_name, full, dir, n->depth + 1);
        free(full);
    }
    closedir(d);
    if (n->nkids > 1) qsort(n->kids, (size_t)n->nkids, sizeof *n->kids, bnode_cmp);
    for (int i = 0; i < n->nkids; i++)
        if (n->kids[i]->is_dir && open && sv_has(open, n->kids[i]->path)) { n->kids[i]->expanded = 1; load(a, n->kids[i], open); }
}

static void open_paths(bnode *n, strv *out) {
    if (n->is_dir && n->expanded) sv_push(out, n->path);
    for (int i = 0; i < n->nkids; i++) open_paths(n->kids[i], out);
}

static void rows_of(app *a, bnode *n) {
    for (int i = 0; i < n->nkids; i++) {
        if (a->w->bro_nrows == a->w->bro_cap) { a->w->bro_cap = a->w->bro_cap ? a->w->bro_cap * 2 : 64; a->w->bro_rows = xrealloc(a->w->bro_rows, sizeof *a->w->bro_rows * (size_t)a->w->bro_cap); }
        a->w->bro_rows[a->w->bro_nrows++] = n->kids[i];
        if (n->kids[i]->is_dir && n->kids[i]->expanded) rows_of(a, n->kids[i]);
    }
}

static hxu_unit list_h(app *a) {                    /* room under the last row for the bar along the bottom */
    int across = a->bro_body && a->w->bro_w > hxu_bounds(a->bro_body).w;
    return a->w->bro_nrows * a->row_h + PAD + (across ? HXU_DP(12) : 0);
}
static sbars bro_bars(app *a) { return (sbars){ .y = &a->w->bro_scroll, .h = list_h(a), .x = &a->w->bro_x, .w = a->w->bro_w }; }

void browser_rows(app *a) {
    a->w->bro_nrows = 0;
    if (a->w->bro_root) rows_of(a, a->w->bro_root);
    a->w->bro_w = 0;                                 /* the widest row: indent, chevron and icon, name */
    for (int i = 0; a->sans && i < a->w->bro_nrows; i++) {
        bnode *n = a->w->bro_rows[i];
        hxu_unit w = PAD + n->depth * INDENT + HXU_DP(32) + text_width(a->sans, a->fs, n->name) + PAD * 2;
        if (w > a->w->bro_w) a->w->bro_w = w;
    }
    if (a->bro_body) {
        scroll_by(&a->w->bro_scroll, 0, 0, list_h(a), hxu_bounds(a->bro_body).h);
        scroll_by(&a->w->bro_x, 0, 0, a->w->bro_w, hxu_bounds(a->bro_body).w);
        hxu_invalidate(a->bro_body);
    }
    if (a->bro_head) hxu_invalidate(a->bro_head);
}

void browser_refresh(app *a) {                      /* read it all again, keeping open folders open */
    if (!a->w->bro_root) return;
    strv open = { 0 };
    open_paths(a->w->bro_root, &open);
    load(a, a->w->bro_root, &open);
    sv_free(&open);
    browser_rows(a);
}

void browser_set_root(app *a, const char *path) {
    strv open = { 0 };
    if (a->w->bro_root) { open_paths(a->w->bro_root, &open); bnode_free(a->w->bro_root); }
    char *real = realpath(path, NULL);
    const char *p = real ? real : path;
    const char *slash = strrchr(p, '/');
    a->w->bro_root = bnode_new(slash && slash[1] ? slash + 1 : p, p, 1, -1);
    a->w->bro_root->expanded = 1;
    load(a, a->w->bro_root, &open);
    sv_free(&open);
    free(real);
    a->w->bro_scroll = a->w->bro_x = 0;
    browser_rows(a);
}

/* ---- what a change on disk means for the rest --------------------------------------------- */

static void changed_on_disk(app *a) {
    browser_refresh(a);
    fnode *t = ftree_scan(&a->w->proj, a->w->tree);           /* the project explorer too */
    ftree_free(a->w->tree);
    a->w->tree = t;
    tree_refresh(a);
}

static char *rel_of(app *a, const char *abs) {      /* the project's name for it, or the path */
    size_t rn = strlen(a->w->proj.root);
    if (!strncmp(abs, a->w->proj.root, rn) && abs[rn] == '/') return xstrdup(abs + rn + 1);
    return xstrdup(abs);
}

/* Open files in what moved from old to new follow it, and so do breakpoints. */
static void moved(app *a, const char *old, const char *new_) {
    size_t on = strlen(old);
    for (int i = 0; i < a->w->ndocs; i++) {
        doc *d = a->w->docs[i];
        if (!d->abs || strncmp(d->abs, old, on) || (d->abs[on] != '/' && d->abs[on])) continue;
        char *abs = xprintf("%s%s", new_, d->abs + on);
        lang_closed(a, d);
        free(d->abs);
        d->abs = abs;
        free(d->rel);
        d->rel = rel_of(a, abs);
        d->mtime = mtime_ns(abs);
        d->lang = hl_lang(d->rel);                      /* a new extension may colour it otherwise */
        d->hl_valid = 0;
        lang_opened(a, d);
        if (d == a->w->cur) {
            a->w->doc_rel = d->rel;
            free(a->w->selected);
            a->w->selected = xstrdup(d->rel);
            char *t = xprintf("%s%s - %s - hxide", ed_modified(&d->ed) ? "* " : "", d->rel, a->w->proj.name);
            hxu_window_title(a->ui, t);
            free(t);
        }
    }
    dbg_bp_move(&a->w->dbg, old, new_);
    if (a->tabs) hxu_invalidate(a->tabs);
    hxu_invalidate(a->code_body);
}

/* ---- the menu's actions --------------------------------------------------------------------- */

static char *target;                                 /* what was right-clicked: a path */
static int   target_dir;

static char *folder_of_target(void) {                /* a folder: itself; a file: where it is */
    if (target_dir) return xstrdup(target);
    const char *s = strrchr(target, '/');
    return s && s != target ? xprintf("%.*s", (int)(s - target), target) : xstrdup("/");
}

static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

static void new_file_done(app *a, const char *name) {
    if (!*name) return;
    char *dir = folder_of_target(), *path = xprintf("%s/%s", dir, name), err[600];
    if (fs_make_file(path, err, sizeof err)) app_status(a, DIAG_ERROR, "%s", err);
    else { changed_on_disk(a); app_open(a, path, 0); app_status(a, DIAG_OK, "made %s", name); }
    free(dir); free(path);
}

static void new_dir_done(app *a, const char *name) {
    if (!*name) return;
    char *dir = folder_of_target(), *path = xprintf("%s/%s", dir, name), err[600];
    if (fs_make_dir(path, err, sizeof err)) app_status(a, DIAG_ERROR, "%s", err);
    else { changed_on_disk(a); app_status(a, DIAG_OK, "made the folder %s", name); }
    free(dir); free(path);
}

static void rename_done(app *a, const char *name) {
    if (!*name || !strcmp(name, base(target))) return;
    if (strchr(name, '/')) { app_status(a, DIAG_ERROR, "a name has no / in it (drag it to move it)"); return; }
    char *dir = xprintf("%.*s", (int)(base(target) - target - 1), target);
    char *to = xprintf("%s/%s", *dir ? dir : "", name), err[600];
    if (fs_move(target, to, err, sizeof err)) app_status(a, DIAG_ERROR, "%s", err);
    else { moved(a, target, to); changed_on_disk(a); app_status(a, DIAG_OK, "renamed %s to %s", base(target), name); }
    free(dir); free(to);
}

static void m_open(app *a, void *arg) { (void)arg; app_open(a, target, 0); }
static void m_new_file(app *a, void *arg) {
    (void)arg;
    char *dir = folder_of_target(), *t = xprintf("New file in %s", dir);
    dialog_prompt(a, t, "", "name.c (any extension)", new_file_done);
    free(t); free(dir);
}
static void m_new_dir(app *a, void *arg) {
    (void)arg;
    char *dir = folder_of_target(), *t = xprintf("New folder in %s", dir);
    dialog_prompt(a, t, "", "name", new_dir_done);
    free(t); free(dir);
}
static void m_rename(app *a, void *arg) {
    (void)arg;
    char *t = xprintf("Rename %s", base(target));
    dialog_prompt(a, t, base(target), "new name", rename_done);
    free(t);
}
static void trash_yes(app *a) { char *t = xstrdup(target); if (!trash_path(a, t)) changed_on_disk(a); free(t); }
static void m_trash(app *a, void *arg) {
    (void)arg;
    char *q = target_dir ? xprintf("Move the folder %s, with everything in it, to the trash?", base(target))
                         : xprintf("Move %s to the trash?", base(target));
    dialog_confirm(a, q, "Move to Trash", trash_yes);
    free(q);
}
static void m_cut_copy(app *a, int cut) {
    sv_free(&a->fclip);
    sv_push(&a->fclip, target);
    a->fclip_cut = cut;
    app_status(a, DIAG_NONE, "%s %s: Paste puts it in a folder", cut ? "cut" : "copied", base(target));
    hxu_invalidate(a->bro_body);
}
static void m_cut(app *a, void *arg) { (void)arg; m_cut_copy(a, 1); }
static void m_copy(app *a, void *arg) { (void)arg; m_cut_copy(a, 0); }
static void m_paste(app *a, void *arg) {
    (void)arg;
    char *dir = folder_of_target(), err[600];
    int done = 0;
    for (int i = 0; i < a->fclip.n; i++) {
        const char *src = a->fclip.v[i];
        char *to = a->fclip_cut ? xprintf("%s/%s", dir, base(src)) : fs_free_name(dir, base(src));
        int bad = a->fclip_cut ? fs_move(src, to, err, sizeof err) : fs_copy(src, to, err, sizeof err);
        if (bad) app_status(a, DIAG_ERROR, "%s", err);
        else { if (a->fclip_cut) moved(a, src, to); done++; }
        free(to);
    }
    if (done) app_status(a, DIAG_OK, "%s %d into %s", a->fclip_cut ? "moved" : "copied", done, base(dir));
    if (a->fclip_cut && done) sv_free(&a->fclip);       /* a cut is pasted once */
    changed_on_disk(a);
    free(dir);
}
static void m_copy_path(app *a, void *arg) {
    (void)arg;
    hxu_clipboard_set(a->ui, target, (int)strlen(target));
    app_status(a, DIAG_NONE, "copied %s", target);
}
static void m_copy_rel(app *a, void *arg) {
    (void)arg;
    char *r = rel_of(a, target);
    hxu_clipboard_set(a->ui, r, (int)strlen(r));
    app_status(a, DIAG_NONE, "copied %s", r);
    free(r);
}
static void m_build(app *a, void *arg) {
    (void)arg;
    char *r = rel_of(a, target);
    app_toggle_exclude(a, r);
    free(r);
    hxu_invalidate(a->bro_body);
}
static void m_root_here(app *a, void *arg) { (void)arg; browser_set_root(a, target); }
static void m_root_project(app *a, void *arg) { (void)arg; browser_set_root(a, a->w->proj.root); }
static void m_hidden(app *a, void *arg) { (void)arg; a->w->bro_hidden = !a->w->bro_hidden; browser_refresh(a); }
static void m_refresh(app *a, void *arg) { (void)arg; changed_on_disk(a); app_status(a, DIAG_NONE, "read the files again"); }

void file_menu(app *a, const char *path, int is_dir, hxu_unit gx, hxu_unit gy, int in_browser) {
    free(target);
    target = xstrdup(path);
    target_dir = is_dir;
    size_t rn = strlen(a->w->proj.root);
    int in_root = !strncmp(path, a->w->proj.root, rn) && path[rn] == '/';
    char *rel = in_root ? xstrdup(path + rn + 1) : NULL;
    int buildable = rel && !a->w->proj.cargo && (is_dir || is_source_file(rel));
    int excluded = rel && proj_classify(&a->w->proj, rel) == FILE_EXCLUDED;
    char paste[64];
    snprintf(paste, sizeof paste, "Paste%s", a->fclip.n ? (a->fclip_cut ? " (move here)" : " (copy here)") : "");
    mitem m[24];
    int n = 0;
#define ITEM(label, keys, live, fn) (m[n++] = (mitem){ (char *)(label), keys, -1, live, 0, fn, NULL })
#define SEP() (m[n++] = (mitem){ NULL, NULL, -1, 0, 1, NULL, NULL })
    if (!is_dir) { ITEM("Open", "Enter", 1, m_open); SEP(); }
    ITEM("New File Here...", NULL, 1, m_new_file);
    ITEM("New Folder Here...", NULL, 1, m_new_dir);
    SEP();
    ITEM("Cut", in_browser ? "Ctrl+X" : NULL, 1, m_cut);
    ITEM("Copy", in_browser ? "Ctrl+C" : NULL, 1, m_copy);
    ITEM(paste, in_browser ? "Ctrl+V" : NULL, a->fclip.n > 0, m_paste);
    SEP();
    ITEM("Rename...", in_browser ? "F2" : NULL, 1, m_rename);
    ITEM("Move to Trash...", in_browser ? "Delete" : NULL, 1, m_trash);
    SEP();
    ITEM("Copy Path", NULL, 1, m_copy_path);
    ITEM("Copy Relative Path", NULL, in_root, m_copy_rel);
    if (buildable) { SEP(); ITEM(excluded ? "Include in the Build" : "Leave Out of the Build", NULL, 1, m_build); }
    if (in_browser) {
        SEP();
        if (is_dir) ITEM("Browse From Here", NULL, 1, m_root_here);
        ITEM("Browse the Project Folder", NULL, strcmp(a->w->bro_root->path, a->w->proj.root) != 0, m_root_project);
        m[n++] = (mitem){ "Show Hidden Files", NULL, a->w->bro_hidden, 1, 0, m_hidden, NULL };
        ITEM("Read Again", NULL, 1, m_refresh);
    }
#undef ITEM
#undef SEP
    menu_popup(a, gx, gy, m, n);
    free(rel);
}

/* ---- drawing -------------------------------------------------------------------------------- */

static void head_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    hxu_fill(c, (hxu_rect){ 0, b.h - HXU_DP(1), b.w, HXU_DP(1) }, 0, C_LINE);
    hxu_unit cy = b.h / 2, x = HXU_DP(8);
    hxu_color up = a->bro_up_hover ? C_TEXT : C_DIM;           /* up a level */
    if (a->bro_up_hover) hxu_fill(c, (hxu_rect){ HXU_DP(3), HXU_DP(3), HXU_DP(20), b.h - HXU_DP(6) }, HXU_DP(4), C_HOVER);
    hxu_line(c, x + HXU_DP(5), cy + HXU_DP(5), x + HXU_DP(5), cy - HXU_DP(5), HXU_DP(1.5), HXU_CAP_ROUND, up);
    hxu_line(c, x + HXU_DP(1), cy - HXU_DP(1), x + HXU_DP(5), cy - HXU_DP(5), HXU_DP(1.5), HXU_CAP_ROUND, up);
    hxu_line(c, x + HXU_DP(9), cy - HXU_DP(1), x + HXU_DP(5), cy - HXU_DP(5), HXU_DP(1.5), HXU_CAP_ROUND, up);
    const char *p = a->w->bro_root ? a->w->bro_root->path : "";
    const char *home = getenv("HOME");
    char shown[1024];
    if (home && *home && !strncmp(p, home, strlen(home)) && (p[strlen(home)] == '/' || !p[strlen(home)]))
        snprintf(shown, sizeof shown, "~%s", p + strlen(home));
    else snprintf(shown, sizeof shown, "%s", p);
    hxu_unit tx = HXU_DP(28), room = b.w - tx - HXU_DP(8);
    const char *t = shown;                              /* the end of a long path */
    hxu_draw_text(c, a->sans, HXU_DP(11), tx, (b.h + a->ascent) / 2 - HXU_DP(2), "FILES", -1, C_DIM);
    hxu_unit fw = text_width(a->sans, HXU_DP(11), "FILES") + HXU_DP(8);
    hxu_unit ell = text_width(a->sans, HXU_DP(12), "\xE2\x80\xA6");
    int cut = 0;
    while (*t && text_width(a->sans, HXU_DP(12), t) > room - fw - (cut ? ell : 0)) { t++; cut = 1; }
    while ((*t & 0xC0) == 0x80) t++;                    /* not in the middle of a character */
    char *line = xprintf("%s%s", cut ? "\xE2\x80\xA6" : "", t);
    hxu_draw_text(c, a->sans, HXU_DP(12), tx + fw, (b.h + a->ascent) / 2 - HXU_DP(2), line, -1, C_FAINT);
    free(line);
}

static int head_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_POINTER_MOVE: { int h = p->x < HXU_DP(24); if (h != a->bro_up_hover) { a->bro_up_hover = h; hxu_invalidate(s); } return 1; }
    case HXU_EV_LEAVE: a->bro_up_hover = 0; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN:
        if (p->button == HXU_BUTTON_LEFT && p->x < HXU_DP(24) && a->w->bro_root && strcmp(a->w->bro_root->path, "/")) {
            char *up = xstrdup(a->w->bro_root->path);
            char *slash = strrchr(up, '/');
            if (slash == up) slash[1] = 0; else *slash = 0;
            browser_set_root(a, up);
            free(up);
        } else if (p->button == HXU_BUTTON_RIGHT && a->w->bro_root) file_menu(a, a->w->bro_root->path, 1, p->gx, p->gy, 1);
        return 1;
    }
    return 0;
}

static int row_at(app *a, hxu_unit y) {
    int i = (y + a->w->bro_scroll - PAD / 2) / a->row_h;
    return y + a->w->bro_scroll < PAD / 2 || i >= a->w->bro_nrows ? -1 : i;
}

static bnode *drop_folder(app *a, int row) {         /* dropped on a file: its folder */
    if (row < 0) return a->w->bro_root;
    bnode *n = a->w->bro_rows[row];
    if (n->is_dir) return n;
    for (int i = row - 1; i >= 0; i--) if (a->w->bro_rows[i]->is_dir && a->w->bro_rows[i]->depth < n->depth) return a->w->bro_rows[i];
    return a->w->bro_root;
}

static void body_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    bnode *drop = a->bro_dragging ? drop_folder(a, a->bro_drop) : NULL;
    for (int i = a->w->bro_scroll / a->row_h; i < a->w->bro_nrows; i++) {
        hxu_unit y = i * a->row_h - a->w->bro_scroll + PAD / 2;
        if (y > b.h) break;
        bnode *n = a->w->bro_rows[i];
        int shown = a->w->cur && a->w->cur->abs && !strcmp(a->w->cur->abs, n->path);
        int cut = a->fclip_cut && sv_has(&a->fclip, n->path);
        if (drop == n) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, 0xFF2D4A33u);
        else if (a->w->bro_sel && !strcmp(a->w->bro_sel, n->path) && hxu_focused(a->ui) == s) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_SEL);
        else if (shown) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, 0xFF2A3346u);
        else if (i == a->bro_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit x = PAD + n->depth * INDENT - a->w->bro_x, cy = y + a->row_h / 2;
        if (n->is_dir) {
            hxu_unit cx = x + HXU_DP(5);
            if (n->expanded) {
                hxu_line(c, cx - HXU_DP(4), cy - HXU_DP(2), cx, cy + HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
                hxu_line(c, cx, cy + HXU_DP(2), cx + HXU_DP(4), cy - HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
            } else {
                hxu_line(c, cx - HXU_DP(2), cy - HXU_DP(4), cx + HXU_DP(2), cy, HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
                hxu_line(c, cx + HXU_DP(2), cy, cx - HXU_DP(2), cy + HXU_DP(4), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
            }
        }
        hxu_unit isz = HXU_DP(13);
        icon_draw(c, n->is_dir ? IC_FOLDER : IC_FILE, (hxu_rect){ x + HXU_DP(13), cy - isz / 2, isz, isz },
                  n->is_dir ? 0xFFC9A24Cu : 0xFF8A8D93u, C_PANEL);
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4;
        hxu_color col = cut ? C_FAINT : n->name[0] == '.' ? C_DIM : C_TEXT;
        hxu_draw_text(c, a->sans, a->fs, x + HXU_DP(32), base, n->name, -1, col);
    }
    sbars sb = bro_bars(a);
    sbars_draw(a, s, c, &sb);
}

/* ---- input ---------------------------------------------------------------------------------- */

static int sel_row(app *a) {
    for (int i = 0; a->w->bro_sel && i < a->w->bro_nrows; i++) if (!strcmp(a->w->bro_rows[i]->path, a->w->bro_sel)) return i;
    return -1;
}

static void select_row(app *a, int i) {
    if (i < 0 || i >= a->w->bro_nrows) return;
    free(a->w->bro_sel);
    a->w->bro_sel = xstrdup(a->w->bro_rows[i]->path);
    hxu_unit y = i * a->row_h, view = hxu_bounds(a->bro_body).h;     /* in view */
    if (y < a->w->bro_scroll) a->w->bro_scroll = y;
    if (y + a->row_h + PAD > a->w->bro_scroll + view) a->w->bro_scroll = y + a->row_h + PAD - view;
    hxu_invalidate(a->bro_body);
}

static void toggle(app *a, bnode *n) {
    n->expanded = !n->expanded;
    if (n->expanded && !n->loaded) load(a, n, NULL);
    browser_rows(a);
}

static void activate(app *a, bnode *n) {
    if (n->is_dir) toggle(a, n);
    else app_open(a, n->path, 0);
}

static int body_key(app *a, const hxu_key *k) {
    int i = sel_row(a), ctrl = (k->mods & HXU_MOD_CTRL) != 0;
    bnode *n = i >= 0 ? a->w->bro_rows[i] : NULL;
    switch (k->key) {
    case HXU_KEY_DOWN: select_row(a, i < 0 ? 0 : i + 1); return 1;
    case HXU_KEY_UP: select_row(a, i <= 0 ? 0 : i - 1); return 1;
    case HXU_KEY_RIGHT: if (n && n->is_dir && !n->expanded) toggle(a, n); else select_row(a, i + 1); return 1;
    case HXU_KEY_LEFT:
        if (n && n->is_dir && n->expanded) toggle(a, n);
        else if (n) for (int j = i - 1; j >= 0; j--) if (a->w->bro_rows[j]->depth < n->depth) { select_row(a, j); break; }
        return 1;
    case HXU_KEY_ENTER: if (n) { if (n->is_dir) toggle(a, n); else app_open(a, n->path, 0); } return 1;
    }
    if (!n && !(ctrl && k->key == 'v')) return 0;
    const char *path = n ? n->path : a->w->bro_root->path;
    int dir = n ? n->is_dir : 1;
    free(target);
    target = xstrdup(path);
    target_dir = dir;
    if (k->key == HXU_KEY_F1 + 1) { m_rename(a, NULL); return 1; }
    if (k->key == HXU_KEY_DELETE && !ctrl) { m_trash(a, NULL); return 1; }
    if (ctrl && k->key == 'c') { m_copy(a, NULL); return 1; }
    if (ctrl && k->key == 'x') { m_cut(a, NULL); return 1; }
    if (ctrl && k->key == 'v') { if (a->fclip.n) m_paste(a, NULL); return 1; }
    return 0;
}

static int body_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_KEY_DOWN) return body_key(a, e->data);
    if (e->type == HXU_EV_FOCUS || e->type == HXU_EV_BLUR) { hxu_invalidate(s); return 1; }
    if (e->type == HXU_EV_RESIZE) {
        scroll_by(&a->w->bro_scroll, 0, 0, list_h(a), hxu_bounds(s).h);
        scroll_by(&a->w->bro_x, 0, 0, a->w->bro_w, hxu_bounds(s).w);
        return 0;
    }
    if (e->type != HXU_EV_POINTER_MOVE && e->type != HXU_EV_POINTER_DOWN && e->type != HXU_EV_POINTER_UP &&
        e->type != HXU_EV_WHEEL && e->type != HXU_EV_LEAVE) return 0;
    sbars sb = bro_bars(a);
    if (sbars_on(a, s, e, &sb)) { a->bro_hover = -1; hxu_invalidate(s); return 1; }
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL:
    {
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        scroll_by(&a->w->bro_scroll, dy, 3 * a->row_h, list_h(a), hxu_bounds(s).h);
        scroll_by(&a->w->bro_x, dx, 6 * a->char_w, a->w->bro_w, hxu_bounds(s).w);
    }
        a->bro_hover = row_at(a, p->y);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_MOVE: {
        if ((p->buttons & 1) && a->bro_press >= 0) {   /* dragging something to a folder */
            hxu_unit dx = p->x - a->bro_press_x, dy = p->y - a->bro_press_y;
            if (!a->bro_dragging && dx * dx + dy * dy > HXU_DP(6) * HXU_DP(6)) { a->bro_dragging = 1; hxu_set_cursor(a->ui, HXU_CURSOR_MOVE); }
            if (a->bro_dragging) { a->bro_drop = row_at(a, p->y); hxu_invalidate(s); }
            return 1;
        }
        int h = row_at(a, p->y);
        if (h != a->bro_hover) { a->bro_hover = h; hxu_invalidate(s); if (h >= 0) app_status(a, DIAG_NONE, "%s", a->w->bro_rows[h]->path); }
        return 1;
    }
    case HXU_EV_LEAVE: a->bro_hover = -1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        int i = row_at(a, p->y);
        if (p->button == HXU_BUTTON_RIGHT) {
            if (i >= 0) select_row(a, i);
            file_menu(a, i >= 0 ? a->w->bro_rows[i]->path : a->w->bro_root->path, i >= 0 ? a->w->bro_rows[i]->is_dir : 1, p->gx, p->gy, 1);
            return 1;
        }
        if (p->button != HXU_BUTTON_LEFT || i < 0) return 1;
        select_row(a, i);
        a->bro_press = i;
        a->bro_press_x = p->x;
        a->bro_press_y = p->y;
        a->bro_dragging = 0;
        return 1;
    }
    case HXU_EV_POINTER_UP: {
        int pressed = a->bro_press;
        a->bro_press = -1;
        if (!a->bro_dragging) {                         /* a click: open it */
            if (pressed >= 0 && pressed < a->w->bro_nrows && row_at(a, p->y) == pressed) activate(a, a->w->bro_rows[pressed]);
            return 1;
        }
        a->bro_dragging = 0;
        hxu_set_cursor(a->ui, HXU_CURSOR_ARROW);
        bnode *to = drop_folder(a, row_at(a, p->y));
        bnode *from = pressed >= 0 && pressed < a->w->bro_nrows ? a->w->bro_rows[pressed] : NULL;
        hxu_invalidate(s);
        if (!from || !to) return 1;
        /* copies: reading the folders again frees the nodes */
        char *src = xstrdup(from->path), *name = xstrdup(from->name), *dir = xstrdup(to->path);
        char *dst = xprintf("%s/%s", strcmp(dir, "/") ? dir : "", name), err[600];
        char *src_dir = xprintf("%.*s", (int)(strrchr(src, '/') - src), src);
        if (strcmp(src_dir, dir)) {                     /* somewhere else */
            if (fs_move(src, dst, err, sizeof err)) app_status(a, DIAG_ERROR, "%s", err);
            else { moved(a, src, dst); changed_on_disk(a); app_status(a, DIAG_OK, "moved %s to %s", name, dir); }
        }
        free(src); free(name); free(dir); free(dst); free(src_dir);
        return 1;
    }
    }
    return 0;
}

void browser_build(app *a, hxu_surface *pane) {
    a->bro_hover = a->bro_press = a->bro_drop = -1;
    a->bro_head = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "files-head", .draw = head_draw, .on = head_on, .user = a });
    a->bro_body = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "browser", .draw = body_draw, .on = body_on, .user = a,
        .flags = HXU_FOCUSABLE });
}

void browser_init_root(app *a) { if (!a->w->bro_root) browser_set_root(a, a->w->proj.root); }

void browser_free_root(app *a) {
    bnode_free(a->w->bro_root);
    a->w->bro_root = NULL;
    free(a->w->bro_rows);
    a->w->bro_rows = NULL;
    a->w->bro_nrows = a->w->bro_cap = 0;
    free(a->w->bro_sel);
    a->w->bro_sel = NULL;
}

void browser_free(app *a) {
    sv_free(&a->fclip);
    free(target);
    target = NULL;
}
