/* debugview.c -- debugging in the window: starting a session, what it says, and
 * the debug pane on the right with the watches and the call stack.
 *
 * The pane is one scrolled list of rows made from the session's trees each
 * time it's drawn: a frame opens to its locals, a struct or pointer opens to
 * what's in it. A value a step changed is drawn in orange.
 */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "cargo.h"
#include "ui.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PAD    HXU_DP(8)
#define INDENT HXU_DP(14)
#define CHEV   HXU_DP(14)       /* the open/close chevron's column */

enum { R_HEAD, R_WATCH, R_FRAME, R_VAR, R_ADD, R_NOTE };

/* ---- rows ---------------------------------------------------------------------------- */

static void add_row(app *a, int kind, int depth, int index, dnode *n) {
    if (a->w->ndrows == a->w->drows_cap) { a->w->drows_cap = a->w->drows_cap ? a->w->drows_cap * 2 : 64; a->w->drows = xrealloc(a->w->drows, sizeof *a->w->drows * (size_t)a->w->drows_cap); }
    a->w->drows[a->w->ndrows++] = (struct drow){ kind, depth, index, n };
}

static void add_tree(app *a, dnode *n, int kind, int depth, int index) {
    add_row(a, kind, depth, index, n);
    if (n->open) for (int i = 0; i < n->nkids; i++) add_tree(a, n->kids[i], R_VAR, depth + 1, -1);
}

static void rows(app *a) {
    a->w->ndrows = 0;
    add_row(a, R_HEAD, 0, 0, NULL);
    for (int i = 0; i < a->w->dbg.nwatches; i++) add_tree(a, a->w->dbg.watches[i], R_WATCH, 0, i);
    add_row(a, R_ADD, 0, 0, NULL);
    add_row(a, R_HEAD, 0, 1, NULL);
    for (int i = 0; i < a->w->dbg.nframes; i++) add_tree(a, a->w->dbg.frames[i], R_FRAME, 0, i);
    if (!a->w->dbg.nframes) add_row(a, R_NOTE, 0, 0, NULL);
}

static int cols(const char *s) { int n = 0; for (; s && *s; s++) n += ((unsigned char)*s & 0xC0) != 0x80; return n; }

/* where a variable's value starts: after its name, and at least two fifths across */
static hxu_unit value_x(app *a, hxu_unit x, const dnode *n, hxu_unit bw) {
    hxu_unit vx = x + cols(n->name) * a->char_w + HXU_DP(12);
    return vx < bw * 2 / 5 ? bw * 2 / 5 : vx;
}

/* how wide the rows are, unscrolled: the widest name and value */
static hxu_unit list_width(app *a) {
    hxu_unit bw = a->dbg_body ? hxu_bounds(a->dbg_body).w : 0, wide = 0;
    for (int i = 0; i < a->w->ndrows; i++) {
        struct drow *r = &a->w->drows[i];
        if (!r->n || (r->kind != R_FRAME && r->kind != R_WATCH && r->kind != R_VAR)) continue;
        hxu_unit x = PAD + r->depth * INDENT + CHEV, right;
        if (r->kind == R_FRAME) right = x + text_width(a->sans, a->fs, r->n->name) + HXU_DP(8) + text_width(a->sans, HXU_DP(12), r->n->value);
        else right = value_x(a, x, r->n, bw) + cols(r->n->value) * a->char_w;
        if (right > wide) wide = right;
    }
    return wide + PAD * 2;
}

static hxu_unit list_height(app *a) {                   /* room under the last row for the bar along the bottom */
    int across = a->dbg_body && list_width(a) > hxu_bounds(a->dbg_body).w;
    return a->w->ndrows * a->row_h + PAD + (across ? SB_SIZE : 0);
}
static sbars dbg_bars(app *a) { return (sbars){ .y = &a->w->dbg_scroll, .h = list_height(a), .x = &a->w->dbg_x, .w = list_width(a) }; }

static int row_at(app *a, hxu_unit y) {
    int i = (y + a->w->dbg_scroll - PAD / 2) / a->row_h;
    return y + a->w->dbg_scroll < PAD / 2 || i >= a->w->ndrows ? -1 : i;
}

static hxu_unit row_y(app *a, int i) { return PAD / 2 + i * a->row_h - a->w->dbg_scroll; }

static int expandable(const struct drow *r) { return r->kind == R_FRAME || (r->n && r->n->ref > 0); }

/* ---- drawing -------------------------------------------------------------------------- */

static void chevron(hxu_canvas *c, hxu_unit cx, hxu_unit cy, int open) {
    if (open) {
        hxu_line(c, cx - HXU_DP(4), cy - HXU_DP(2), cx, cy + HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
        hxu_line(c, cx, cy + HXU_DP(2), cx + HXU_DP(4), cy - HXU_DP(2), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
    } else {
        hxu_line(c, cx - HXU_DP(2), cy - HXU_DP(4), cx + HXU_DP(2), cy, HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
        hxu_line(c, cx + HXU_DP(2), cy, cx - HXU_DP(2), cy + HXU_DP(4), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
    }
}

static const char *state_note(app *a, hxu_color *col) {
    *col = C_DIM;
    switch (a->w->dbg.state) {
    case DBG_STARTING: return "starting";
    case DBG_RUNNING: *col = C_OK; return "running";
    case DBG_STOPPED: *col = C_WARN; return a->w->dbg.reason ? a->w->dbg.reason : "stopped";
    }
    return "";
}

static void dbg_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, 0, C_PANEL);
    rows(a);
    scroll_by(&a->w->dbg_x, 0, 0, list_width(a), b.w);       /* rows went: not past the end */
    hxu_unit fs = HXU_DP(12);
    for (int i = a->w->dbg_scroll / a->row_h; i < a->w->ndrows; i++) {
        hxu_unit y = row_y(a, i);
        if (y > b.h) break;
        if (y + a->row_h < 0) continue;
        struct drow *r = &a->w->drows[i];
        hxu_unit base = y + a->ascent + (a->row_h - a->ascent) / 4, cy = y + a->row_h / 2;
        if (r->kind == R_HEAD) {
            hxu_draw_text(c, a->sans, HXU_DP(11), PAD, base, r->index ? "CALL STACK" : "WATCH", -1, C_DIM);
            if (r->index) {
                hxu_color col;
                const char *note = state_note(a, &col);
                hxu_unit w = text_width(a->sans, HXU_DP(11), note);
                hxu_draw_text(c, a->sans, HXU_DP(11), b.w - w - PAD * 2, base, note, -1, col);
            }
            continue;
        }
        if (r->kind == R_ADD) {
            if (!a->watch_editing)
                hxu_draw_text(c, a->sans, fs, PAD + CHEV, base, "+ add a watch", -1, i == a->dbg_hover ? C_TEXT : C_FAINT);
            continue;
        }
        if (r->kind == R_NOTE) {
            const char *t = a->w->dbg.state == DBG_OFF ? "F5 builds and debugs; F9 sets a breakpoint" : "";
            hxu_draw_text(c, a->sans, fs, PAD + CHEV, base, t, -1, C_FAINT);
            continue;
        }
        dnode *n = r->n;
        int sel = r->kind == R_FRAME && r->index == a->w->dbg.sel && a->w->dbg.state == DBG_STOPPED;
        if (sel) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_SEL);
        else if (i == a->dbg_hover) hxu_fill(c, (hxu_rect){ 0, y, b.w, a->row_h }, 0, C_HOVER);
        hxu_unit x = PAD + r->depth * INDENT - a->w->dbg_x;   /* rows scroll across; headings and the x stay */
        if (expandable(r)) chevron(c, x + CHEV / 2 - HXU_DP(2), cy, n->open);
        x += CHEV;
        if (r->kind == R_FRAME) {
            hxu_unit w = hxu_draw_text(c, a->sans, a->fs, x, base, n->name, -1, n->path ? C_TEXT : C_FAINT);
            hxu_draw_text(c, a->sans, fs, x + w + HXU_DP(8), base, n->value, -1, C_FAINT);
            continue;
        }
        hxu_draw_text(c, a->mono, a->fs, x, base, n->name, -1, r->kind == R_WATCH ? 0xFF9CC2F7u : C_TEXT);
        hxu_unit vx = value_x(a, x + a->w->dbg_x, n, b.w) - a->w->dbg_x;
        const char *v = n->loading && !*n->value ? "..." : n->value;
        hxu_draw_text(c, a->mono, a->fs, vx, base, v, -1, n->error ? C_FAINT : n->changed ? C_CHANGED : 0xFFB5BAC1u);
        if (r->kind == R_WATCH && i == a->dbg_hover) {     /* x: take it off */
            hxu_unit xx = b.w - SB_SIZE - HXU_DP(18);      /* clear of the scroll bar */
            hxu_fill(c, (hxu_rect){ xx - HXU_DP(6), y, HXU_DP(24), a->row_h }, 0, C_HOVER);
            hxu_line(c, xx, cy - HXU_DP(4), xx + HXU_DP(8), cy + HXU_DP(4), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
            hxu_line(c, xx, cy + HXU_DP(4), xx + HXU_DP(8), cy - HXU_DP(4), HXU_DP(1.5), HXU_CAP_ROUND, C_DIM);
        }
    }
    sbars sb = dbg_bars(a);
    sbars_draw(a, s, c, &sb);
}

/* ---- the watch field ------------------------------------------------------------------------- */

static void place_watch(app *a) {
    if (!a->watch_editing) { hxu_set_anchor(a->watch_box, HXU_PIN(0, 0), -HXU_DP(10), -HXU_DP(10), -HXU_DP(9), -HXU_DP(9)); return; }
    rows(a);
    int at = 0;
    for (int i = 0; i < a->w->ndrows; i++) if (a->w->drows[i].kind == R_ADD) at = i;
    hxu_unit y = row_y(a, at);
    hxu_set_anchor(a->watch_box, (hxu_anchor){ 0, 0, 65536, 0 }, PAD + CHEV - HXU_DP(6), y - HXU_DP(2), -PAD, y + a->row_h + HXU_DP(2));
}

static void watch_close(app *a) {
    a->watch_editing = 0;
    place_watch(a);
    hxu_focus(a->code_body);
    hxu_invalidate(a->dbg_body);
}

static void watch_open(app *a) {
    a->watch_editing = 1;
    ed_free(&a->watch.ed);
    ed_init(&a->watch.ed);
    a->watch.x = 0;
    place_watch(a);
    hxu_focus(a->watch_box);
    hxu_invalidate(a->dbg_body);
}

static int watch_key(app *a, field *f, const hxu_key *k) {
    if (k->key == HXU_KEY_ESCAPE) { watch_close(a); return 1; }
    if (k->key != HXU_KEY_ENTER) return 0;
    char *t = ed_text(&f->ed, NULL);
    if (*t) dbg_watch_add(&a->w->dbg, t);
    free(t);
    watch_close(a);
    return 1;
}

/* ---- clicks -------------------------------------------------------------------------- */

static void show_frame(app *a, int i) {
    dnode *f = i >= 0 && i < a->w->dbg.nframes ? a->w->dbg.frames[i] : NULL;
    free(a->w->sel_path);
    a->w->sel_path = NULL;
    if (!f || !f->path) return;
    a->w->sel_path = realpath(f->path, NULL);
    if (!a->w->sel_path) a->w->sel_path = xstrdup(f->path);
    a->w->sel_line = f->line;
    if (mtime_ns(a->w->sel_path) < 0) return;
    app_open(a, a->w->sel_path, f->line);
    if (a->w->cur) a->w->cur->mark_line = 0;                 /* the frame's colour says where */
}

static int dbg_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_POINTER_DOWN || e->type == HXU_EV_POINTER_MOVE || e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_LEAVE) {
        rows(a);
        sbars sb = dbg_bars(a);
        int took = sbars_on(a, s, e, &sb);
        if (took == 2) place_watch(a);
        if (took) { a->dbg_hover = -1; hxu_invalidate(s); return 1; }
    }
    hxu_pointer *p = e->data;
    switch (e->type) {
    case HXU_EV_WHEEL:
        rows(a);
    {
        int32_t dx = p->wheel_x, dy = p->wheel_y;
        if (p->mods & HXU_MOD_SHIFT) { dx = dy; dy = 0; }
        scroll_by(&a->w->dbg_scroll, dy, 3 * a->row_h, list_height(a), hxu_bounds(s).h);
        scroll_by(&a->w->dbg_x, dx, 6 * a->char_w, list_width(a), hxu_bounds(s).w);
    }
        a->dbg_hover = row_at(a, p->y);
        place_watch(a);
        hxu_invalidate(s);
        return 1;
    case HXU_EV_POINTER_MOVE: {
        rows(a);
        int h = row_at(a, p->y);
        if (h == a->dbg_hover) return 1;
        a->dbg_hover = h;
        hxu_invalidate(s);
        struct drow *r = h >= 0 ? &a->w->drows[h] : NULL;
        if (r && r->n && r->kind != R_FRAME)
            app_status(a, DIAG_NONE, "%s%s%s = %s", r->n->name, r->n->type ? ": " : "", r->n->type ? r->n->type : "", r->n->value);
        else if (r && r->kind == R_FRAME && r->n->path)
            app_status(a, DIAG_NONE, "%s  %s:%d", r->n->name, r->n->path, r->n->line);
        return 1;
    }
    case HXU_EV_LEAVE: a->dbg_hover = -1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_DOWN: {
        if (p->button != HXU_BUTTON_LEFT) return 1;
        rows(a);
        int i = row_at(a, p->y);
        if (i < 0) return 1;
        struct drow *r = &a->w->drows[i];
        hxu_unit cx = PAD + r->depth * INDENT - a->w->dbg_x;
        if (r->kind == R_ADD) watch_open(a);
        else if (r->kind == R_WATCH && p->x >= hxu_bounds(s).w - SB_SIZE - HXU_DP(26)) dbg_watch_remove(&a->w->dbg, r->index);
        else if (r->kind == R_FRAME && (p->x < cx || p->x >= cx + CHEV)) {   /* the frame: look at it */
            if (a->w->dbg.state == DBG_STOPPED) { dbg_select(&a->w->dbg, r->index); show_frame(a, r->index); }
        } else if (r->n && expandable(r)) dbg_toggle(&a->w->dbg, r->n);
        hxu_invalidate(s);
        hxu_invalidate(a->code_body);
        return 1;
    }
    }
    return 0;
}

void dview_build(app *a, hxu_surface *pane) {
    a->dbg_hover = -1;
    a->dbg_body = hxu_surface_new(pane, &(hxu_surface_desc){ .name = "stack", .anchor = HXU_STRETCH,
        .draw = dbg_draw, .on = dbg_on, .user = a });
    a->watch_box = field_new(a, &a->watch, pane, "watch", 0, "an expression, Enter adds it", NULL, watch_key);
    place_watch(a);
}

/* ---- the session ------------------------------------------------------------------------------ */

static void dbg_drain(hxu *ui, void *arg) {          /* on the UI thread, for its project */
    (void)ui;
    ws *w = arg;
    ws *was = ws_enter(w->a, w);
    __atomic_store_n(&w->dbg_posted, 0, __ATOMIC_RELEASE);
    dbg_pump(&w->dbg);
    ws_leave(w->a, was);
}

static void dbg_wake(void *ctx) {                   /* the adapter's reader thread: only its own project */
    ws *w = ctx;
    if (!__atomic_exchange_n(&w->dbg_posted, 1, __ATOMIC_ACQ_REL)) hxu_post(w->a->ui, dbg_drain, w);
}

static void program_says(app *a, const char *text, int console, int flush) {
    buf_adds(&a->w->prog_out, text ? text : "");
    char *s = a->w->prog_out.s, *nl;
    while (s && (nl = strchr(s, '\n'))) {
        *nl = 0;
        if (nl > s && nl[-1] == '\r') nl[-1] = 0;
        if (console) out_add_at(a, s, DIAG_NOTE, "", 0, 0);
        else out_add(a, s);
        s = nl + 1;
    }
    size_t rest = s ? strlen(s) : 0;
    if (rest && flush) { out_add(a, s); rest = 0; }
    if (s && s != a->w->prog_out.s) memmove(a->w->prog_out.s, s, rest + 1);
    a->w->prog_out.n = rest;
}

static void set_exec(app *a) {
    free(a->w->exec_path);
    a->w->exec_path = NULL;
    dnode *top = a->w->dbg.nframes ? a->w->dbg.frames[0] : NULL;
    if (top && top->path) {
        a->w->exec_path = realpath(top->path, NULL);
        if (!a->w->exec_path) a->w->exec_path = xstrdup(top->path);
        a->w->exec_line = top->line;
    }
}

/* the code view to where it stopped: the first frame with source (stopped in libc, it's the caller) */
void debug_show_stop(app *a) {
    int look = 0;
    while (look < a->w->dbg.nframes && !(a->w->dbg.frames[look]->path && mtime_ns(a->w->dbg.frames[look]->path) >= 0)) look++;
    if (look == a->w->dbg.nframes) look = 0;
    if (look) dbg_select(&a->w->dbg, look);
    show_frame(a, look);
    dnode *f = look < a->w->dbg.nframes ? a->w->dbg.frames[look] : NULL;
    app_status(a, DIAG_WARNING, "debug: %s in %s%s%s (F5 continues, F10 over, F11 into, Shift+F11 out)",
               a->w->dbg.reason ? a->w->dbg.reason : "stopped", f ? f->name : "?", f && *f->value ? ", " : "", f ? f->value : "");
}

static void notify(void *ctx, int what, const char *text) {
    ws *w = ctx;
    app *a = w->a;
    ws *was = ws_enter(a, w);
    int bg = w != a->vis;                               /* a project in a background tab */
    switch (what) {
    case DBG_N_OUTPUT: program_says(a, text, 0, 0); break;
    case DBG_N_CONSOLE: program_says(a, text, 1, 0); break;
    case DBG_N_ERROR:
        app_status(a, DIAG_ERROR, "debug: %s", text);
        out_add_at(a, text, DIAG_ERROR, "", 0, 0);
        break;
    case DBG_N_STATE:
        if (w->dbg.state == DBG_OFF) {
            program_says(a, "", 0, 1);
            char *t = xprintf("debugging ended: %s", text ? text : "");
            out_add_at(a, t, w->dbg.exit_code > 0 ? DIAG_WARNING : DIAG_NOTE, "", 0, 0);
            app_status(a, w->dbg.exit_code > 0 ? DIAG_WARNING : DIAG_OK, "debug: %s", text ? text : "ended");
            free(t);
            free(w->exec_path); w->exec_path = NULL;
            free(w->sel_path); w->sel_path = NULL;
            w->seen_stop = 0;
            w->dbg_exited = bg;
        } else if (w->dbg.state == DBG_RUNNING) {
            free(w->exec_path); w->exec_path = NULL;   /* nowhere in particular until it stops */
            free(w->sel_path); w->sel_path = NULL;
            w->seen_stop = 0;
            if (!bg) app_status(a, DIAG_OK, "debug: running (F6 pauses, Shift+F5 stops)");
        } else if (!bg) app_status(a, DIAG_NONE, "debug: %s", text ? text : "");
        chrome_refresh(a);
        break;
    case DBG_N_STOPPED:
        set_exec(a);
        if (!bg) { debug_show_stop(a); chrome_refresh(a); break; }
        w->seen_stop = 1;                               /* shown when its tab is: say so meanwhile */
        dnode *f = NULL;
        for (int i = 0; i < w->dbg.nframes && !f; i++) if (w->dbg.frames[i]->path) f = w->dbg.frames[i];
        app_status(a, DIAG_WARNING, "stopped at %s%s%s%s", text ? text : "a stop", f ? ", " : "", f ? f->value : "",
                   f ? "" : "");
        break;
    }
    projects_changed(a);
    if (!bg) {
        if (a->dbg_body) hxu_invalidate(a->dbg_body);
        if (a->code_body) hxu_invalidate(a->code_body);
        if (a->tabs) hxu_invalidate(a->tabs);           /* the arrow on the tab it's stopped in */
    }
    ws_leave(a, was);
}

/* The breakpoints and watches, and the target and config picked, kept in .hxide/session between
   runs; paths in the project are relative. */
static char *session_path(app *a) { return xprintf("%s/.hxide/session", a->w->proj.root); }

static void session_load(app *a) {
    char *sp = session_path(a);
    char *text = read_file(sp, NULL);
    free(sp);
    if (!text) return;
    char *target = NULL, *config = NULL;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        if (starts_with(line, "target ")) { free(target); target = xstrdup(line + 7); continue; }
        if (starts_with(line, "config ")) { free(config); config = xstrdup(line + 7); continue; }
        if (starts_with(line, "break ")) {
            char *colon = strrchr(line, ':');
            if (!colon) continue;
            *colon = 0;
            char *path = line[6] == '/' ? xstrdup(line + 6) : xprintf("%s/%s", a->w->proj.root, line + 6);
            if (dbg_bp_find(&a->w->dbg, path, atoi(colon + 1)) < 0) dbg_bp_toggle(&a->w->dbg, path, atoi(colon + 1));
            free(path);
        } else if (starts_with(line, "watch ")) dbg_watch_add(&a->w->dbg, line + 6);
    }
    free(text);
    if (target && sv_has(&a->w->proj.targets, target) && (!a->w->proj.target || strcmp(target, a->w->proj.target)))
        app_set_target(a, target);
    if (config && proj_config(&a->w->proj, config)) snprintf(a->w->config, sizeof a->w->config, "%s", config);
    free(target); free(config);
}

static void session_save(app *a) {
    char *sp = session_path(a);
    int picked = a->w->proj.target ? strcmp(a->w->proj.target, a->w->proj.targets.v[0]) : 0;
    picked |= strcmp(a->w->config, "debug") != 0;
    if (!a->w->dbg.nbps && !a->w->dbg.nwatches && !picked && mtime_ns(sp) < 0) { free(sp); return; }
    buf b = { 0 };
    buf_adds(&b, "# hxide: breakpoints and watches, and what's picked\n");
    if (a->w->proj.target) buf_addf(&b, "target %s\n", a->w->proj.target);
    buf_addf(&b, "config %s\n", a->w->config);
    size_t rn = strlen(a->w->proj.root);
    for (int i = 0; i < a->w->dbg.nbps; i++) {
        const char *p = a->w->dbg.bps[i].path;
        if (!strncmp(p, a->w->proj.root, rn) && p[rn] == '/') p += rn + 1;
        buf_addf(&b, "break %s:%d\n", p, a->w->dbg.bps[i].line);
    }
    for (int i = 0; i < a->w->dbg.nwatches; i++) buf_addf(&b, "watch %s\n", a->w->dbg.watches[i]->name);
    write_file(sp, b.s, b.n);
    free(sp);
    buf_free(&b);
}

void dview_init(app *a) {
    dbg_init(&a->w->dbg, notify, a->w);
    session_load(a);
}

static void show_pane(app *a) {
    if (a->w->dbg_shown) return;
    a->w->dbg_shown = 1;
    app_relayout(a);
}

void debug_start(app *a) {
    if (a->w->dbg.state != DBG_OFF) return;
    if (strcmp(a->w->proj.kind, "exe")) { app_status(a, DIAG_ERROR, "debug: %s is a library; only programs can be debugged", a->w->proj.name); return; }
    if (a->w->running) { app_status(a, DIAG_WARNING, "%s is still running", a->w->running); return; }
    show_pane(a);
    a->w->debug_after_build = 1;
    app_run(a, "build");
    if (!a->w->running) a->w->debug_after_build = 0;
}

/* what's debugged, from the root: dist/<config>/<name> -- for cargo, `main =` if
   it's given, else the package's name, else the only program cargo made */
static char *program_of(app *a) {
    const project *p = &a->w->proj;
    if (!p->cargo) {
        char *dir = proj_outdir(p, a->w->config), *rel = xprintf("dist/%s/%s", dir, p->output);
        free(dir);
        return rel;
    }
    char *rel = xprintf("dist/%s/%s", a->w->config, p->main && p->cargo ? p->main : p->name);
    if (!p->cargo || px_exe_exists(rel)) return rel;
    free(rel);
    rel = NULL;
    char *dir = xprintf("dist/%s", a->w->config);
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    while (d && (e = readdir(d))) {
        char *f = xprintf("%s/%s", dir, e->d_name);
        struct stat st;
        if (e->d_name[0] != '.' && !stat(f, &st) && S_ISREG(st.st_mode) && (st.st_mode & 0111) && !ends_with(f, ".so")) {
            n++;
            free(rel);
            rel = f;
        } else free(f);
    }
    if (d) closedir(d);
    free(dir);
    if (n == 1) return rel;
    free(rel);
    if (n) app_status(a, DIAG_ERROR, "debug: cargo made %d programs; say which in a .hxproj beside Cargo.toml (build = cargo, main = NAME)", n);
    else app_status(a, DIAG_ERROR, "debug: cargo made no program in dist/%s", a->w->config);
    return NULL;
}

/* Rust's own lldb formatters, from the toolchain: a String, Vec or Option shows what's in it */
static void rust_formatters(strv *init) {
    char *root = rust_sysroot();
    if (!root) return;
    char *py = xprintf("%s/lib/rustlib/etc/lldb_lookup.py", root), *cmds = xprintf("%s/lib/rustlib/etc/lldb_commands", root);
    /* lldb before 19 lacks two calls the formatters make: for enums, and for a String's text */
    sv_push(init, "script if not hasattr(lldb.SBValue, 'GetSyntheticValue'): "
                  "lldb.SBValue.GetSyntheticValue = lambda self: (lambda v: (v.SetPreferSyntheticValue(True), v)[1])(self.GetNonSyntheticValue())");
    sv_push(init, "script if not hasattr(lldb.SBValue, 'GetValueAsAddress'): "
                  "lldb.SBValue.GetValueAsAddress = lambda self: self.GetValueAsUnsigned()");
    if (!access(py, R_OK)) sv_push_own(init, xprintf("command script import \"%s\"", py));
    if (!access(cmds, R_OK)) sv_push_own(init, xprintf("command source -s 0 \"%s\"", cmds));
    char *hash = rust_commit(), *src = xprintf("%s/lib/rustlib/src/rust", root);
    if (hash && is_dir(src))                          /* std's frames open its source (rustup component add rust-src) */
        sv_push_own(init, xprintf("settings append target.source-map /rustc/%s \"%s\"", hash, src));
    free(hash); free(src);
    free(py); free(cmds); free(root);
}

void debug_built(app *a, int ok) {
    if (!a->w->debug_after_build) return;
    a->w->debug_after_build = 0;
    if (!ok) return;
    char *adapter = dbg_find_adapter();
    if (!adapter) { app_status(a, DIAG_ERROR, "debug: no lldb-dap found (install lldb, or set HXIDE_LLDB_DAP)"); return; }
    char *rel = program_of(a);
    if (!rel) { free(adapter); return; }
    char *program = xprintf("%s/%s", a->w->proj.root, rel);
    strv init = { 0 };
    if (a->w->proj.cargo) rust_formatters(&init);
    buf line = { 0 };
    buf_addf(&line, "$ debug %s", rel);
    free(rel);
    for (int i = 0; i < a->w->proj.args.n; i++) buf_addf(&line, " %s", a->w->proj.args.v[i]);
    out_add(a, line.s);
    buf_free(&line);
    a->w->prog_out.n = 0;
    char err[512];
    if (dbg_start(&a->w->dbg, adapter, program, &a->w->proj.args, &a->w->proj.env, &init, a->w->proj.root, "build/lldb-dap.log", dbg_wake, a->w, err, sizeof err))
        app_status(a, DIAG_ERROR, "debug: %s", err);
    sv_free(&init);
    free(adapter);
    free(program);
    chrome_refresh(a);
}

void debug_continue_or_start(app *a) {
    if (a->w->dbg.state == DBG_STOPPED) dbg_continue(&a->w->dbg);
    else if (a->w->dbg.state == DBG_OFF) debug_start(a);
}

void debug_toggle_bp(app *a) {
    if (!a->w->cur || !a->w->cur->ok) return;
    dbg_bp_toggle(&a->w->dbg, a->w->cur->abs, a->w->cur->ed.cur.line + 1);
    hxu_invalidate(a->code_body);
}

void debug_add_watch_at_caret(app *a) {
    doc *d = a->w->cur;
    if (!d || !d->ok) return;
    char *t = NULL;
    if (ed_has_sel(&d->ed)) {
        size_t n;
        t = ed_sel_text(&d->ed, &n);
        if (strchr(t, '\n')) { free(t); return; }
    } else {                                           /* the name under the caret, with what it's a member of */
        const eline *l = &d->ed.l[d->ed.cur.line];
        int s = d->ed.cur.col, e = d->ed.cur.col;
#define ID(ch) ((ch) == '_' || ((ch) >= 'a' && (ch) <= 'z') || ((ch) >= 'A' && (ch) <= 'Z') || ((ch) >= '0' && (ch) <= '9'))
        while (e < l->n && ID(l->s[e])) e++;
        for (;;) {
            while (s > 0 && ID(l->s[s - 1])) s--;
            if (s > 0 && l->s[s - 1] == '.') { s--; continue; }
            if (s > 1 && l->s[s - 1] == '>' && l->s[s - 2] == '-') { s -= 2; continue; }
            break;
        }
#undef ID
        if (e > s) t = xprintf("%.*s", e - s, l->s + s);
    }
    if (t && *t) {
        dbg_watch_add(&a->w->dbg, t);
        show_pane(a);
        app_status(a, DIAG_NONE, "watching %s", t);
    }
    free(t);
    hxu_invalidate(a->dbg_body);
}

int debug_busy(app *a) {
    return a->w->debug_after_build || a->w->dbg.state == DBG_STARTING || a->w->dbg.state == DBG_RUNNING || dbg_busy(&a->w->dbg);
}

void dview_free(app *a) {
    session_save(a);
    dbg_free(&a->w->dbg);
    free(a->w->drows);
    a->w->drows = NULL;
    a->w->drows_cap = 0;
    free(a->w->exec_path); free(a->w->sel_path);
    buf_free(&a->w->prog_out);
}
