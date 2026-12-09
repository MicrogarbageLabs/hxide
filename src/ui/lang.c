/* lang.c -- clangd in the editor: keeping it in step with what's typed, completion as
 * you type, go to definition, and its diagnostics. The server is optional: without
 * it (or with HXIDE_CLANGD=none) the editor works as before. */
#define _XOPEN_SOURCE 700
#include "hilite.h"
#include "ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SYNC_DELAY 300000           /* us after the last keystroke */
#define ROWS       10               /* completions shown at once */
#define POP_W      HXU_DP(460)

static int ident(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

/* ---- the server ------------------------------------------------------------------------ */

static void drain(hxu *ui, void *arg);

static void wake(void *ctx) {                     /* the reader thread: one drain at a time */
    app *a = ctx;
    if (!__atomic_exchange_n(&a->lsp_posted, 1, __ATOMIC_ACQ_REL)) hxu_post(a->ui, drain, a);
}

void lang_start(app *a) {
    const char *env = getenv("HXIDE_CLANGD");
    strv argv = { 0 };
    if (env && !strcmp(env, "none")) return;
    if (env && *env) split_words(env, &argv);
    else {
        const char *names[] = { "clangd", "clangd-19", "clangd-18", "clangd-17", "clangd-16", "clangd-15", NULL };
        for (int i = 0; names[i] && !argv.n; i++) if (find_in_path(names[i])) sv_push(&argv, names[i]);
        if (!argv.n) { app_status(a, DIAG_NONE, "no clangd: completion is off (sudo apt install clangd)"); return; }
        sv_push_own(&argv, xprintf("--compile-commands-dir=%s/build", a->proj.root));
        sv_push(&argv, "--header-insertion=never");
        sv_push(&argv, "--log=error");
    }
    sv_push_own(&argv, NULL);
    mkdirs("build");
    a->lsp = lsp_start(argv.v, a->proj.root, "build/clangd.log", wake, a);
    argv.n--;
    sv_free(&argv);
}

void lang_stop(app *a) {
    if (!a->lsp) return;
    lsp_stop(a->lsp);
    a->lsp = NULL;
}

static char *uri_of(app *a, const doc *d) {
    char *path = d->rel[0] == '/' ? xstrdup(d->rel) : xprintf("%s/%s", a->proj.root, d->rel);
    char *u = path_to_uri(path);
    free(path);
    return u;
}

static void text_doc(buf *b, app *a, const doc *d) {
    char *u = uri_of(a, d);
    buf_adds(b, "\"textDocument\":{\"uri\":");
    json_put_str(b, u);
    free(u);
}

void lang_opened(app *a, doc *d) {
    if (!a->lsp || d->lang != LANG_C || !d->ok || d->lsp_open) return;
    size_t n;
    char *t = ed_text(&d->ed, &n);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    int cxx = !ends_with(d->rel, ".c");
    buf_addf(&b, ",\"languageId\":\"%s\",\"version\":%llu,\"text\":", cxx ? "cpp" : "c", (unsigned long long)d->ed.version);
    json_put_strn(&b, t, n);
    buf_adds(&b, "}}");
    lsp_notify(a->lsp, "textDocument/didOpen", b.s);
    buf_free(&b);
    free(t);
    d->lsp_open = 1;
    d->lsp_version = d->ed.version;
}

static void sync_doc(app *a, doc *d) {
    if (!a->lsp || !d->lsp_open || d->lsp_version == d->ed.version) return;
    size_t n;
    char *t = ed_text(&d->ed, &n);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, ",\"version\":%llu},\"contentChanges\":[{\"text\":", (unsigned long long)d->ed.version);
    json_put_strn(&b, t, n);
    buf_adds(&b, "}]}");
    lsp_notify(a->lsp, "textDocument/didChange", b.s);
    buf_free(&b);
    free(t);
    d->lsp_version = d->ed.version;
}

void lang_edited(app *a, doc *d) {
    if (!a->lsp || !d->lsp_open) return;
    a->sync_due = hxu_time_us(a->ui) + SYNC_DELAY;
    hxu_wake_at(a->ui, a->sync_due);
}

static void clear_diags(doc *d);

void lang_closed(app *a, doc *d) {
    if (a->comp_doc == d) { lang_comp_close(a); a->comp_doc = NULL; }
    if (a->lsp && d->lsp_open) {
        buf b = { 0 };
        buf_add(&b, "{", 1);
        text_doc(&b, a, d);
        buf_adds(&b, "}}");
        lsp_notify(a->lsp, "textDocument/didClose", b.s);
        buf_free(&b);
    }
    d->lsp_open = 0;
    clear_diags(d);
}

void lang_saved(app *a, doc *d) {
    if (!a->lsp || !d->lsp_open) return;
    sync_doc(a, d);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_adds(&b, "}}");
    lsp_notify(a->lsp, "textDocument/didSave", b.s);
    buf_free(&b);
}

void lang_tick(app *a, uint64_t now) {
    if (!a->sync_due) return;
    if (now < a->sync_due) { hxu_wake_at(a->ui, a->sync_due); return; }
    a->sync_due = 0;
    for (int i = 0; i < a->ndocs; i++) sync_doc(a, a->docs[i]);
}

/* ---- diagnostics ---------------------------------------------------------------------------- */

static doc *doc_by_uri(app *a, const char *uri) {
    char *path = uri_to_path(uri);
    if (!path) return NULL;
    size_t rn = strlen(a->proj.root);
    const char *rel = !strncmp(path, a->proj.root, rn) && path[rn] == '/' ? path + rn + 1 : path;
    doc *d = doc_find(a, rel);
    free(path);
    return d;
}

static void clear_diags(doc *d) {
    for (int i = 0; i < d->ndiags; i++) free(d->diags[i].msg);
    free(d->diags);
    d->diags = NULL;
    d->ndiags = 0;
}

static void got_diags(app *a, const json *params) {
    doc *d = doc_by_uri(a, json_str(json_get(params, "uri"), ""));
    if (!d) return;
    clear_diags(d);
    const json *list = json_get(params, "diagnostics");
    d->diags = xmalloc(sizeof *d->diags * (size_t)(json_len(list) + 1));
    for (int i = 0; i < json_len(list); i++) {
        const json *x = json_at(list, i);
        ldiag *g = &d->diags[d->ndiags++];
        g->line = (int)json_num(json_path(x, "range.start.line"), 0);
        g->col = (int)json_num(json_path(x, "range.start.character"), 0);
        g->end_line = (int)json_num(json_path(x, "range.end.line"), g->line);
        g->end_col = (int)json_num(json_path(x, "range.end.character"), g->col);
        g->severity = (int)json_num(json_get(x, "severity"), 1);
        g->msg = xstrdup(json_str(json_get(x, "message"), ""));
        char *nl = strchr(g->msg, '\n');                 /* clangd adds notes on further lines */
        if (nl) *nl = 0;
    }
    hxu_invalidate(a->code_body);
    hxu_invalidate(a->status);
}

const ldiag *lang_diag_at(doc *d, int line, int col) {
    const ldiag *best = NULL;
    for (int i = 0; i < d->ndiags; i++) {
        const ldiag *g = &d->diags[i];
        if (line < g->line || line > g->end_line) continue;
        if (!best || g->severity < best->severity ||
            (g->severity == best->severity && abs(g->col - col) < abs(best->col - col))) best = g;
    }
    return best;
}

/* ---- completion ---------------------------------------------------------------------------- */

static void free_items(app *a) {
    for (int i = 0; i < a->nitems; i++) {
        citem *c = &a->items[i];
        free(c->label); free(c->insert); free(c->detail); free(c->filter); free(c->sort);
    }
    free(a->items); free(a->shown);
    a->items = NULL; a->shown = NULL; a->nitems = a->nshown = 0;
}

void lang_comp_close(app *a) {
    if (!a->comp_open) return;
    a->comp_open = 0;
    a->comp_id = 0;
    free_items(a);
    hxu_set_flags(a->comp_pop, HXU_HIDDEN, 0);
    hxu_invalidate(a->code_body);
}

/* what's been typed of the word, from its start to the caret */
static char *prefix(app *a) {
    editor *e = &a->comp_doc->ed;
    if (e->cur.line != a->comp_start.line || e->cur.col < a->comp_start.col) return NULL;
    const eline *l = &e->l[e->cur.line];
    return xprintf("%.*s", e->cur.col - a->comp_start.col, l->s + a->comp_start.col);
}

/* how well `typed` matches `name`: 3 same start and case, 2 same start, 1 the letters in order, 0 no */
static int score(const char *name, const char *typed) {
    size_t n = strlen(typed);
    if (!strncmp(name, typed, n)) return 3;
    if (!strncasecmp(name, typed, n)) return 2;
    const char *p = name;
    for (const char *t = typed; *t; t++) {
        while (*p && tolower((unsigned char)*p) != tolower((unsigned char)*t)) p++;
        if (!*p) return 0;
        p++;
    }
    return 1;
}

static app *sort_app;
static int by_rank(const void *x, const void *y) {
    const citem *a = &sort_app->items[*(const int *)x], *b = &sort_app->items[*(const int *)y];
    int c = strcmp(a->sort ? a->sort : a->filter, b->sort ? b->sort : b->filter);
    return c ? c : strcmp(a->filter, b->filter);
}

static void place_pop(app *a) {
    hxu_unit x, y;
    code_caret_xy(a, &x, &y);
    char *p = prefix(a);
    x -= (hxu_unit)(p ? strlen(p) : 0) * a->char_w + HXU_DP(26);
    free(p);
    hxu_rect pane = hxu_bounds(a->code_pane);
    int rows = a->nshown < ROWS ? a->nshown : ROWS;
    hxu_unit h = rows * a->row_h + HXU_DP(8);
    if (x + POP_W > pane.w) x = pane.w - POP_W;
    if (x < 0) x = 0;
    if (y + h > pane.h && y - a->row_h - h > 0) y = y - a->row_h - h;   /* no room below: above */
    hxu_set_anchor(a->comp_pop, HXU_PIN(0, 0), x, y, x + POP_W, y + h);
    hxu_set_flags(a->comp_pop, 0, HXU_HIDDEN);
    hxu_raise(a->comp_pop);
    hxu_invalidate(a->comp_pop);
}

static void refilter(app *a) {
    char *p = prefix(a);
    if (!p) { lang_comp_close(a); return; }
    a->nshown = 0;
    a->shown = xrealloc(a->shown, sizeof *a->shown * (size_t)(a->nitems + 1));
    sort_app = a;
    for (int best = 3; best >= 1; best--) {         /* the best matches first; each lot in clangd's order */
        int start = a->nshown;
        for (int i = 0; i < a->nitems; i++) if (score(a->items[i].filter, p) == best) a->shown[a->nshown++] = i;
        if (a->nshown - start > 1) qsort(a->shown + start, (size_t)(a->nshown - start), sizeof *a->shown, by_rank);
    }
    int exact = a->nshown == 1 && !strcmp(a->items[a->shown[0]].filter, p);
    free(p);
    if (!a->nshown || exact) { lang_comp_close(a); return; }   /* nothing, or already typed in full */
    a->csel = 0;
    a->ctop = 0;
    place_pop(a);
}

static void got_items(app *a, const json *result) {
    if (!a->comp_doc || a->comp_doc != a->cur) return;
    free_items(a);
    const json *list = result && result->type == J_ARR ? result : json_get(result, "items");
    a->comp_incomplete = json_num(json_get(result, "isIncomplete"), 0) != 0;
    int n = json_len(list);
    a->items = xmalloc(sizeof *a->items * (size_t)(n + 1));
    for (int i = 0; i < n; i++) {
        const json *x = json_at(list, i);
        citem *c = &a->items[a->nitems];
        memset(c, 0, sizeof *c);
        const char *label = json_str(json_get(x, "label"), "");
        while (*label == ' ' || !strncmp(label, "\xe2\x80\xa2", 3)) label += *label == ' ' ? 1 : 3;   /* clangd's " " and "•" */
        c->label = xstrdup(label);
        const json *te = json_get(x, "textEdit");
        const char *ins = json_str(json_get(te, "newText"), json_str(json_get(x, "insertText"), NULL));
        if (!ins) {                                  /* the label up to its ( */
            size_t k = 0;
            while (label[k] && ident((unsigned char)label[k])) k++;
            c->insert = xprintf("%.*s", (int)k, label);
        } else c->insert = xstrdup(ins);
        const json *start = json_path(te, "range.start");
        if (!start) start = json_path(te, "insert.start");
        if (start) { c->has_range = 1; c->from = (epos){ (int)json_num(json_get(start, "line"), 0), (int)json_num(json_get(start, "character"), 0) }; }
        c->filter = xstrdup(json_str(json_get(x, "filterText"), c->insert));
        const char *sort = json_str(json_get(x, "sortText"), NULL);
        c->sort = sort ? xstrdup(sort) : NULL;
        c->detail = xstrdup(json_str(json_get(x, "detail"), ""));
        c->kind = (int)json_num(json_get(x, "kind"), 0);
        a->nitems++;
    }
    a->comp_open = 1;
    refilter(a);
}

static void request_completion(app *a, const char *trigger) {
    doc *d = a->cur;
    if (!a->lsp || !d || !d->lsp_open) return;
    sync_doc(a, d);
    editor *e = &d->ed;
    const eline *l = &e->l[e->cur.line];
    int s = e->cur.col;
    while (s > 0 && ident((unsigned char)l->s[s - 1])) s--;
    a->comp_start = (epos){ e->cur.line, s };
    a->comp_doc = d;
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, "},\"position\":{\"line\":%d,\"character\":%d},\"context\":{\"triggerKind\":%d", e->cur.line, e->cur.col, trigger ? 2 : 1);
    if (trigger) { buf_adds(&b, ",\"triggerCharacter\":"); json_put_str(&b, trigger); }
    buf_adds(&b, "}}");
    a->comp_id = lsp_request(a->lsp, "textDocument/completion", b.s);
    a->comp_waiting = 1;
    buf_free(&b);
}

void lang_complete(app *a, int explicit_) {
    (void)explicit_;
    request_completion(a, NULL);
}

void lang_typed(app *a, const char *t) {
    doc *d = a->cur;
    if (!a->lsp || !d || !d->lsp_open) return;
    editor *e = &d->ed;
    const eline *l = &e->l[e->cur.line];
    int c = e->cur.col;
    unsigned char ch = (unsigned char)t[0];
    if (a->comp_open) {
        if (ident(ch)) { if (a->comp_incomplete) request_completion(a, NULL); else refilter(a); return; }
        lang_comp_close(a);
    }
    if (ch == '.' || (ch == '>' && c >= 2 && l->s[c - 2] == '-') || (ch == ':' && c >= 2 && l->s[c - 2] == ':')) {
        char tr[2] = { (char)ch, 0 };
        request_completion(a, tr);
        return;
    }
    if (!ident(ch)) return;
    int s = c;
    while (s > 0 && ident((unsigned char)l->s[s - 1])) s--;
    if (c - s >= 2 && !isdigit((unsigned char)l->s[s])) {   /* two letters of a name: ask */
        int quiet = 0;                               /* ... unless it's in a comment or a string */
        unsigned char k[1024];
        if (l->n <= (int)sizeof k) {
            hl_line(d->lang, 0, l->s, l->n, k);
            quiet = k[s] == HL_COMMENT || k[s] == HL_STRING;
        }
        if (!quiet) request_completion(a, NULL);
    }
}

void lang_after_key(app *a, const hxu_key *k) {
    if (!a->comp_open) return;
    if (k->key == HXU_KEY_BACKSPACE) refilter(a);    /* still the same word: fewer letters */
    else lang_comp_close(a);
}

static void accept(app *a) {
    if (!a->nshown) { lang_comp_close(a); return; }
    citem *c = &a->items[a->shown[a->csel]];
    editor *e = &a->comp_doc->ed;
    epos from = c->has_range && c->from.line == e->cur.line && c->from.col <= e->cur.col ? c->from : a->comp_start;
    e->anchor = from;                                 /* what's typed of it gives way to all of it */
    ed_paste(e, c->insert, strlen(c->insert));
    lang_comp_close(a);
    code_changed(a);
    lang_edited(a, a->comp_doc);
}

int lang_comp_key(app *a, const hxu_key *k) {
    if (!a->comp_open) return 0;
    switch (k->key) {
    case HXU_KEY_ESCAPE: lang_comp_close(a); return 1;
    case HXU_KEY_ENTER: case HXU_KEY_TAB: accept(a); return 1;
    case HXU_KEY_UP: case HXU_KEY_DOWN: case HXU_KEY_PAGE_UP: case HXU_KEY_PAGE_DOWN: {
        int step = k->key == HXU_KEY_UP ? -1 : k->key == HXU_KEY_DOWN ? 1 : k->key == HXU_KEY_PAGE_UP ? -ROWS : ROWS;
        a->csel = (a->csel + step + a->nshown) % a->nshown;
        if (k->key == HXU_KEY_PAGE_UP || k->key == HXU_KEY_PAGE_DOWN) a->csel = a->csel < 0 ? 0 : a->csel;
        if (a->csel < a->ctop) a->ctop = a->csel;
        if (a->csel >= a->ctop + ROWS) a->ctop = a->csel - ROWS + 1;
        hxu_invalidate(a->comp_pop);
        return 1;
    }
    case HXU_KEY_LEFT: case HXU_KEY_RIGHT: case HXU_KEY_HOME: case HXU_KEY_END: lang_comp_close(a); return 0;
    }
    return 0;
}

/* the popup */
static hxu_color kind_color(int kind, char *letter) {
    switch (kind) {
    case 2: case 3: case 4: *letter = 'f'; return 0xFFCF8E6Du;      /* method, function, constructor */
    case 5: case 6: case 10: *letter = 'v'; return 0xFF56A8F5u;     /* field, variable, property */
    case 7: case 22: case 25: *letter = 't'; return 0xFF6AAB73u;    /* class, struct, type parameter */
    case 13: case 20: *letter = 'e'; return 0xFFB3AE60u;            /* enum, enum member */
    case 14: *letter = 'k'; return 0xFF8C8F94u;                     /* keyword */
    case 9: *letter = 'n'; return 0xFF8C8F94u;                      /* module / namespace */
    case 15: *letter = 's'; return 0xFF8C8F94u;                     /* snippet */
    case 17: *letter = 'h'; return 0xFF8C8F94u;                     /* file: a header */
    case 21: *letter = 'c'; return 0xFF2AACB8u;                     /* constant */
    default: *letter = 'm'; return 0xFFC77DBBu;                     /* text, macros and the rest */
    }
}

static void pop_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_shadow(c, b, HXU_DP(6), HXU_DP(12), 0x80000000u);
    hxu_fill(c, b, HXU_DP(6), C_PANEL);
    hxu_stroke(c, b, HXU_DP(6), HXU_DP(1), C_LINE);
    for (int r = 0; r < ROWS && a->ctop + r < a->nshown; r++) {
        int i = a->ctop + r;
        citem *it = &a->items[a->shown[i]];
        hxu_unit y = HXU_DP(4) + r * a->row_h, base = y + a->ascent + (a->row_h - a->ascent) / 4;
        if (i == a->csel) hxu_fill(c, (hxu_rect){ HXU_DP(3), y, b.w - HXU_DP(6), a->row_h }, HXU_DP(4), C_SEL);
        char letter;
        hxu_color kc = kind_color(it->kind, &letter);
        hxu_fill(c, (hxu_rect){ HXU_DP(8), y + HXU_DP(3), a->row_h - HXU_DP(6), a->row_h - HXU_DP(6) }, HXU_DP(3), (kc & 0x00FFFFFFu) | 0x40000000u);
        hxu_draw_text(c, a->mono, HXU_DP(11), HXU_DP(8) + (a->row_h - HXU_DP(6) - a->char_w) / 2, base - HXU_DP(1), &letter, 1, kc);
        hxu_unit lx = HXU_DP(14) + a->row_h;
        hxu_unit w = hxu_draw_text(c, a->mono, a->fs, lx, base, it->label, -1, C_TEXT);
        if (*it->detail) {
            hxu_unit dw = text_width(a->sans, HXU_DP(12), it->detail);
            hxu_unit dx = b.w - dw - HXU_DP(10);
            if (dx > lx + w + HXU_DP(16)) hxu_draw_text(c, a->sans, HXU_DP(12), dx, base, it->detail, -1, C_DIM);
        }
    }
    if (a->nshown > ROWS) {                           /* where in the list */
        hxu_unit h = b.h * ROWS / a->nshown, y = (b.h - h) * a->ctop / (a->nshown - ROWS);
        hxu_fill(c, (hxu_rect){ b.w - HXU_DP(4), y, HXU_DP(2), h }, HXU_DP(1), 0x60FFFFFFu);
    }
}

static int pop_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    if (e->type == HXU_EV_WHEEL) {
        a->ctop += p->wheel_y > 0 ? 1 : p->wheel_y < 0 ? -1 : 0;
        if (a->ctop > a->nshown - ROWS) a->ctop = a->nshown - ROWS;
        if (a->ctop < 0) a->ctop = 0;
        hxu_invalidate(s);
        return 1;
    }
    if (e->type == HXU_EV_POINTER_DOWN) {
        int i = a->ctop + (p->y - HXU_DP(4)) / a->row_h;
        if (i >= 0 && i < a->nshown) { a->csel = i; accept(a); }
        hxu_focus(a->code_body);
        return 1;
    }
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_POINTER_MOVE;
}

/* ---- go to definition ---------------------------------------------------------------------- */

void lang_goto_def(app *a) {
    doc *d = a->cur;
    if (!a->lsp || !d || !d->lsp_open) { app_status(a, DIAG_WARNING, "go to definition needs clangd"); return; }
    sync_doc(a, d);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, "},\"position\":{\"line\":%d,\"character\":%d}}", d->ed.cur.line, d->ed.cur.col);
    a->def_id = lsp_request(a->lsp, "textDocument/definition", b.s);
    buf_free(&b);
}

static void jump(app *a, const char *uri, int line, int col) {
    char *path = uri_to_path(uri);
    if (!path) return;
    if (a->cur) {                                     /* to come back to */
        if (a->nback == 32) { free(a->back[0].rel); memmove(a->back, a->back + 1, sizeof a->back[0] * 31); a->nback--; }
        a->back[a->nback].rel = xstrdup(a->cur->rel);
        a->back[a->nback].at = a->cur->ed.cur;
        a->nback++;
    }
    app_open(a, path, line + 1);
    if (a->cur && a->cur->ok) { ed_set_cursor(&a->cur->ed, (epos){ line, col }, 0); code_changed(a); }
    free(path);
}

void lang_go_back(app *a) {
    if (!a->nback) return;
    a->nback--;
    app_open(a, a->back[a->nback].rel, 0);
    if (a->cur && a->cur->ok) { ed_set_cursor(&a->cur->ed, a->back[a->nback].at, 0); code_changed(a); }
    free(a->back[a->nback].rel);
}

static void got_definition(app *a, const json *result) {
    const json *loc = result && result->type == J_ARR ? json_at(result, 0) : result;
    if (!loc || loc->type != J_OBJ) { app_status(a, DIAG_WARNING, "no definition found"); return; }
    const char *uri = json_str(json_get(loc, "uri"), json_str(json_get(loc, "targetUri"), NULL));
    const json *start = json_path(loc, json_get(loc, "uri") ? "range.start" : "targetSelectionRange.start");
    if (!uri || !start) return;
    jump(a, uri, (int)json_num(json_get(start, "line"), 0), (int)json_num(json_get(start, "character"), 0));
}

/* ---- what the server says -------------------------------------------------------------------- */

static void drain(hxu *ui, void *arg) {
    (void)ui;
    app *a = arg;
    __atomic_store_n(&a->lsp_posted, 0, __ATOMIC_RELEASE);
    if (!a->lsp) return;
    json *m;
    while ((m = lsp_take(a->lsp))) {
        const char *method = json_str(json_get(m, "method"), NULL);
        const json *id = json_get(m, "id");
        if (method && id) lsp_reply(a->lsp, id, NULL);              /* the server asks (progress tokens and such) */
        else if (method && !strcmp(method, "textDocument/publishDiagnostics")) got_diags(a, json_get(m, "params"));
        else if (!method && id) {
            int n = (int)json_num(id, -1);
            if (n == a->comp_id && a->comp_id) { a->comp_waiting = 0; got_items(a, json_get(m, "result")); }
            else if (n == a->def_id && a->def_id) { a->def_id = 0; got_definition(a, json_get(m, "result")); }
            if (json_num(id, -1) == 1 && lsp_ready(a->lsp)) {        /* just initialized: the files already open */
                for (int i = 0; i < a->ndocs; i++) lang_opened(a, a->docs[i]);
                app_status(a, DIAG_NONE, "clangd is ready");
            }
        }
        json_free(m);
    }
    if (!lsp_alive(a->lsp)) {
        app_status(a, DIAG_WARNING, "clangd stopped (see build/clangd.log); completion is off");
        lsp_stop(a->lsp);
        a->lsp = NULL;
        for (int i = 0; i < a->ndocs; i++) { a->docs[i]->lsp_open = 0; clear_diags(a->docs[i]); }
        lang_comp_close(a);
        hxu_invalidate(a->code_body);
    }
}

void lang_build_popup(app *a) {
    a->comp_pop = hxu_surface_new(a->code_pane, &(hxu_surface_desc){ .name = "completion", .anchor = HXU_PIN(0, 0),
        .r = POP_W, .b = HXU_DP(100), .flags = HXU_HIDDEN, .draw = pop_draw, .on = pop_on, .user = a });
}

void lang_free(app *a) {
    lang_comp_close(a);
    free_items(a);
    for (int i = 0; i < a->nback; i++) free(a->back[i].rel);
    for (int i = 0; i < a->ndocs; i++) clear_diags(a->docs[i]);
}
