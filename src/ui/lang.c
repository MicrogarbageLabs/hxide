/* lang.c -- the language server in the editor (clangd, or rust-analyzer for a cargo
 * project): keeping it in step with what's typed, completion as you type, go to
 * definition, and its diagnostics. The server is optional: without it (or with
 * HXIDE_CLANGD=none, HXIDE_RUST_ANALYZER=none) the editor works as before. */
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

static void wake(void *ctx) {                     /* the reader thread: one drain at a time, for its project */
    ws *w = ctx;
    if (!__atomic_exchange_n(&w->lsp_posted, 1, __ATOMIC_ACQ_REL)) hxu_post(w->a->ui, drain, w);
}

/* the server's name, for what the status line says */
static const char *server(app *a) { return a->w->proj.cargo ? "rust-analyzer" : "clangd"; }

/* rust-analyzer's own cargo check goes under build/ too, apart from the build's, so neither waits on the other */
static char *ra_options(app *a) {
    buf b = { 0 };
    char *dir = xprintf("%s/build/rust-analyzer", a->w->proj.root);
    buf_adds(&b, "{\"cargo\":{\"targetDir\":");
    json_put_str(&b, dir);
    buf_adds(&b, "},\"checkOnSave\":true}");
    free(dir);
    return b.s;
}

static void rust_start(app *a) {
    const char *env = getenv("HXIDE_RUST_ANALYZER");
    strv argv = { 0 };
    if (env && !strcmp(env, "none")) return;
    if (env && *env) split_words(env, &argv);
    else if (find_in_path("rust-analyzer")) sv_push(&argv, "rust-analyzer");
    else { app_status(a, DIAG_NONE, "no rust-analyzer: completion is off (rustup component add rust-analyzer)"); return; }
    sv_push_own(&argv, NULL);
    mkdirs("build");
    char *opts = ra_options(a);
    a->w->lsp = lsp_start(argv.v, a->w->proj.root, "build/rust-analyzer.log", opts, wake, a->w);
    free(opts);
    argv.n--;
    sv_free(&argv);
}

void lang_start(app *a) {
    if (a->w->proj.cargo) { rust_start(a); return; }
    const char *env = getenv("HXIDE_CLANGD");
    strv argv = { 0 };
    if (env && !strcmp(env, "none")) return;
    if (env && *env) split_words(env, &argv);
    else {
        const char *names[] = { "clangd", "clangd-19", "clangd-18", "clangd-17", "clangd-16", "clangd-15", NULL };
        for (int i = 0; names[i] && !argv.n; i++) if (find_in_path(names[i])) sv_push(&argv, names[i]);
        if (!argv.n) { app_status(a, DIAG_NONE, "no clangd: completion is off (sudo apt install clangd)"); return; }
        sv_push_own(&argv, xprintf("--compile-commands-dir=%s/build", a->w->proj.root));
        sv_push(&argv, "--header-insertion=never");
        sv_push(&argv, "--log=error");
    }
    sv_push_own(&argv, NULL);
    mkdirs("build");
    a->w->lsp = lsp_start(argv.v, a->w->proj.root, "build/clangd.log", NULL, wake, a->w);
    argv.n--;
    sv_free(&argv);
}

void lang_stop(app *a) {
    if (!a->w->lsp) return;
    lsp_stop(a->w->lsp);
    a->w->lsp = NULL;
}

static char *uri_of(app *a, const doc *d) {
    char *path = d->rel[0] == '/' ? xstrdup(d->rel) : xprintf("%s/%s", a->w->proj.root, d->rel);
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
    if (!a->w->lsp || d->lang != (a->w->proj.cargo ? LANG_RUST : LANG_C) || !d->ok || d->lsp_open) return;
    size_t n;
    char *t = ed_text(&d->ed, &n);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    int cxx = !ends_with(d->rel, ".c");
    const char *id = d->lang == LANG_RUST ? "rust" : cxx ? "cpp" : "c";
    buf_addf(&b, ",\"languageId\":\"%s\",\"version\":%llu,\"text\":", id, (unsigned long long)d->ed.version);
    json_put_strn(&b, t, n);
    buf_adds(&b, "}}");
    lsp_notify(a->w->lsp, "textDocument/didOpen", b.s);
    buf_free(&b);
    free(t);
    d->lsp_open = 1;
    d->lsp_version = d->ed.version;
}

static void sync_doc(app *a, doc *d) {
    if (!a->w->lsp || !d->lsp_open || d->lsp_version == d->ed.version) return;
    size_t n;
    char *t = ed_text(&d->ed, &n);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, ",\"version\":%llu},\"contentChanges\":[{\"text\":", (unsigned long long)d->ed.version);
    json_put_strn(&b, t, n);
    buf_adds(&b, "}]}");
    lsp_notify(a->w->lsp, "textDocument/didChange", b.s);
    buf_free(&b);
    free(t);
    d->lsp_version = d->ed.version;
}

void lang_edited(app *a, doc *d) {
    if (!a->w->lsp || !d->lsp_open) return;
    a->w->sync_due = hxu_time_us(a->ui) + SYNC_DELAY;
    hxu_wake_at(a->ui, a->w->sync_due);
}

static void clear_diags(doc *d);

void lang_closed(app *a, doc *d) {
    if (a->w->comp_doc == d) { lang_comp_close(a); a->w->comp_doc = NULL; }
    if (a->w->lsp && d->lsp_open) {
        buf b = { 0 };
        buf_add(&b, "{", 1);
        text_doc(&b, a, d);
        buf_adds(&b, "}}");
        lsp_notify(a->w->lsp, "textDocument/didClose", b.s);
        buf_free(&b);
    }
    d->lsp_open = 0;
    clear_diags(d);
}

void lang_saved(app *a, doc *d) {
    if (!a->w->lsp || !d->lsp_open) return;
    sync_doc(a, d);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_adds(&b, "}}");
    lsp_notify(a->w->lsp, "textDocument/didSave", b.s);
    buf_free(&b);
}

void lang_tick(app *a, uint64_t now) {
    if (!a->w->sync_due) return;
    if (now < a->w->sync_due) { hxu_wake_at(a->ui, a->w->sync_due); return; }
    a->w->sync_due = 0;
    for (int i = 0; i < a->w->ndocs; i++) sync_doc(a, a->w->docs[i]);
}

/* ---- diagnostics ---------------------------------------------------------------------------- */

static doc *doc_by_uri(app *a, const char *uri) {
    char *path = uri_to_path(uri);
    if (!path) return NULL;
    size_t rn = strlen(a->w->proj.root);
    const char *rel = !strncmp(path, a->w->proj.root, rn) && path[rn] == '/' ? path + rn + 1 : path;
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
    for (int i = 0; i < a->w->nitems; i++) {
        citem *c = &a->w->items[i];
        free(c->label); free(c->insert); free(c->detail); free(c->filter); free(c->sort);
    }
    free(a->w->items); free(a->w->shown);
    a->w->items = NULL; a->w->shown = NULL; a->w->nitems = a->w->nshown = 0;
}

void lang_comp_close(app *a) {
    if (!a->w->comp_open) return;
    a->w->comp_open = 0;
    a->w->comp_id = 0;
    free_items(a);
    hxu_set_flags(a->comp_pop, HXU_HIDDEN, 0);
    hxu_invalidate(a->code_body);
}

/* what's been typed of the word, from its start to the caret */
static char *prefix(app *a) {
    editor *e = &a->w->comp_doc->ed;
    if (e->cur.line != a->w->comp_start.line || e->cur.col < a->w->comp_start.col) return NULL;
    const eline *l = &e->l[e->cur.line];
    return xprintf("%.*s", e->cur.col - a->w->comp_start.col, l->s + a->w->comp_start.col);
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
    const citem *a = &sort_app->w->items[*(const int *)x], *b = &sort_app->w->items[*(const int *)y];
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
    int rows = a->w->nshown < ROWS ? a->w->nshown : ROWS;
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
    a->w->nshown = 0;
    a->w->shown = xrealloc(a->w->shown, sizeof *a->w->shown * (size_t)(a->w->nitems + 1));
    sort_app = a;
    for (int best = 3; best >= 1; best--) {         /* the best matches first; each lot in clangd's order */
        int start = a->w->nshown;
        for (int i = 0; i < a->w->nitems; i++) if (score(a->w->items[i].filter, p) == best) a->w->shown[a->w->nshown++] = i;
        if (a->w->nshown - start > 1) qsort(a->w->shown + start, (size_t)(a->w->nshown - start), sizeof *a->w->shown, by_rank);
    }
    int exact = a->w->nshown == 1 && !strcmp(a->w->items[a->w->shown[0]].filter, p);
    free(p);
    if (!a->w->nshown || exact) { lang_comp_close(a); return; }   /* nothing, or already typed in full */
    a->w->csel = 0;
    a->w->ctop = 0;
    place_pop(a);
}

static void got_items(app *a, const json *result) {
    if (!a->w->comp_doc || a->w->comp_doc != a->w->cur) return;
    free_items(a);
    const json *list = result && result->type == J_ARR ? result : json_get(result, "items");
    a->w->comp_incomplete = json_num(json_get(result, "isIncomplete"), 0) != 0;
    int n = json_len(list);
    a->w->items = xmalloc(sizeof *a->w->items * (size_t)(n + 1));
    for (int i = 0; i < n; i++) {
        const json *x = json_at(list, i);
        citem *c = &a->w->items[a->w->nitems];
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
        a->w->nitems++;
    }
    a->w->comp_open = 1;
    refilter(a);
}

static void request_completion(app *a, const char *trigger) {
    doc *d = a->w->cur;
    if (!a->w->lsp || !d || !d->lsp_open) return;
    sync_doc(a, d);
    editor *e = &d->ed;
    const eline *l = &e->l[e->cur.line];
    int s = e->cur.col;
    while (s > 0 && ident((unsigned char)l->s[s - 1])) s--;
    a->w->comp_start = (epos){ e->cur.line, s };
    a->w->comp_doc = d;
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, "},\"position\":{\"line\":%d,\"character\":%d},\"context\":{\"triggerKind\":%d", e->cur.line, e->cur.col, trigger ? 2 : 1);
    if (trigger) { buf_adds(&b, ",\"triggerCharacter\":"); json_put_str(&b, trigger); }
    buf_adds(&b, "}}");
    a->w->comp_id = lsp_request(a->w->lsp, "textDocument/completion", b.s);
    a->w->comp_waiting = 1;
    buf_free(&b);
}

void lang_complete(app *a, int explicit_) {
    (void)explicit_;
    request_completion(a, NULL);
}

void lang_typed(app *a, const char *t) {
    doc *d = a->w->cur;
    if (!a->w->lsp || !d || !d->lsp_open) return;
    editor *e = &d->ed;
    const eline *l = &e->l[e->cur.line];
    int c = e->cur.col;
    unsigned char ch = (unsigned char)t[0];
    if (a->w->comp_open) {
        if (ident(ch)) { if (a->w->comp_incomplete) request_completion(a, NULL); else refilter(a); return; }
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
    if (!a->w->comp_open) return;
    if (k->key == HXU_KEY_BACKSPACE) refilter(a);    /* still the same word: fewer letters */
    else lang_comp_close(a);
}

static void accept(app *a) {
    if (!a->w->nshown) { lang_comp_close(a); return; }
    citem *c = &a->w->items[a->w->shown[a->w->csel]];
    editor *e = &a->w->comp_doc->ed;
    epos from = c->has_range && c->from.line == e->cur.line && c->from.col <= e->cur.col ? c->from : a->w->comp_start;
    e->anchor = from;                                 /* what's typed of it gives way to all of it */
    ed_paste(e, c->insert, strlen(c->insert));
    lang_comp_close(a);
    code_changed(a);
    lang_edited(a, a->w->comp_doc);
}

int lang_comp_key(app *a, const hxu_key *k) {
    if (!a->w->comp_open) return 0;
    switch (k->key) {
    case HXU_KEY_ESCAPE: lang_comp_close(a); return 1;
    case HXU_KEY_ENTER: case HXU_KEY_TAB: accept(a); return 1;
    case HXU_KEY_UP: case HXU_KEY_DOWN: case HXU_KEY_PAGE_UP: case HXU_KEY_PAGE_DOWN: {
        int step = k->key == HXU_KEY_UP ? -1 : k->key == HXU_KEY_DOWN ? 1 : k->key == HXU_KEY_PAGE_UP ? -ROWS : ROWS;
        a->w->csel = (a->w->csel + step + a->w->nshown) % a->w->nshown;
        if (k->key == HXU_KEY_PAGE_UP || k->key == HXU_KEY_PAGE_DOWN) a->w->csel = a->w->csel < 0 ? 0 : a->w->csel;
        if (a->w->csel < a->w->ctop) a->w->ctop = a->w->csel;
        if (a->w->csel >= a->w->ctop + ROWS) a->w->ctop = a->w->csel - ROWS + 1;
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
    for (int r = 0; r < ROWS && a->w->ctop + r < a->w->nshown; r++) {
        int i = a->w->ctop + r;
        citem *it = &a->w->items[a->w->shown[i]];
        hxu_unit y = HXU_DP(4) + r * a->row_h, base = y + a->ascent + (a->row_h - a->ascent) / 4;
        if (i == a->w->csel) hxu_fill(c, (hxu_rect){ HXU_DP(3), y, b.w - HXU_DP(6), a->row_h }, HXU_DP(4), C_SEL);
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
    if (a->w->nshown > ROWS) {                           /* where in the list */
        hxu_unit h = b.h * ROWS / a->w->nshown, y = (b.h - h) * a->w->ctop / (a->w->nshown - ROWS);
        hxu_fill(c, (hxu_rect){ b.w - HXU_DP(4), y, HXU_DP(2), h }, HXU_DP(1), 0x60FFFFFFu);
    }
}

static int pop_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    hxu_pointer *p = e->data;
    if (e->type == HXU_EV_WHEEL) {
        a->w->ctop += p->wheel_y > 0 ? 1 : p->wheel_y < 0 ? -1 : 0;
        if (a->w->ctop > a->w->nshown - ROWS) a->w->ctop = a->w->nshown - ROWS;
        if (a->w->ctop < 0) a->w->ctop = 0;
        hxu_invalidate(s);
        return 1;
    }
    if (e->type == HXU_EV_POINTER_DOWN) {
        int i = a->w->ctop + (p->y - HXU_DP(4)) / a->row_h;
        if (i >= 0 && i < a->w->nshown) { a->w->csel = i; accept(a); }
        hxu_focus(a->code_body);
        return 1;
    }
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_POINTER_MOVE;
}

/* ---- go to definition ---------------------------------------------------------------------- */

void lang_goto_def(app *a) {
    doc *d = a->w->cur;
    if (!a->w->lsp || !d || !d->lsp_open) { app_status(a, DIAG_WARNING, "go to definition needs %s", server(a)); return; }
    sync_doc(a, d);
    buf b = { 0 };
    buf_add(&b, "{", 1);
    text_doc(&b, a, d);
    buf_addf(&b, "},\"position\":{\"line\":%d,\"character\":%d}}", d->ed.cur.line, d->ed.cur.col);
    a->w->def_id = lsp_request(a->w->lsp, "textDocument/definition", b.s);
    buf_free(&b);
}

static void jump(app *a, const char *uri, int line, int col) {
    char *path = uri_to_path(uri);
    if (!path) return;
    if (a->w->cur) {                                     /* to come back to */
        if (a->w->nback == 32) { free(a->w->back[0].rel); memmove(a->w->back, a->w->back + 1, sizeof a->w->back[0] * 31); a->w->nback--; }
        a->w->back[a->w->nback].rel = xstrdup(a->w->cur->rel);
        a->w->back[a->w->nback].at = a->w->cur->ed.cur;
        a->w->nback++;
    }
    app_open(a, path, line + 1);
    if (a->w->cur && a->w->cur->ok) { ed_set_cursor(&a->w->cur->ed, (epos){ line, col }, 0); code_changed(a); }
    free(path);
}

void lang_go_back(app *a) {
    if (!a->w->nback) return;
    a->w->nback--;
    app_open(a, a->w->back[a->w->nback].rel, 0);
    if (a->w->cur && a->w->cur->ok) { ed_set_cursor(&a->w->cur->ed, a->w->back[a->w->nback].at, 0); code_changed(a); }
    free(a->w->back[a->w->nback].rel);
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

static void drain_in(app *a);

static void drain(hxu *ui, void *arg) {               /* on the UI thread, with its project the working one */
    (void)ui;
    ws *w = arg;
    ws *was = ws_enter(w->a, w);
    drain_in(w->a);
    ws_leave(w->a, was);
}

static void drain_in(app *a) {
    __atomic_store_n(&a->w->lsp_posted, 0, __ATOMIC_RELEASE);
    if (!a->w->lsp) return;
    json *m;
    while ((m = lsp_take(a->w->lsp))) {
        const char *method = json_str(json_get(m, "method"), NULL);
        const json *id = json_get(m, "id");
        if (method && id && !strcmp(method, "workspace/configuration") && a->w->proj.cargo) {
            buf r = { 0 };                                              /* rust-analyzer asks for its settings */
            char *opts = ra_options(a);
            buf_adds(&r, "[");
            int n = json_len(json_path(m, "params.items"));
            for (int i = 0; i < n; i++) { if (i) buf_adds(&r, ","); buf_adds(&r, opts); }
            buf_adds(&r, "]");
            lsp_reply(a->w->lsp, id, r.s);
            free(opts);
            buf_free(&r);
        }
        else if (method && id) lsp_reply(a->w->lsp, id, NULL);         /* the server asks (progress tokens and such) */
        else if (method && !strcmp(method, "textDocument/publishDiagnostics")) got_diags(a, json_get(m, "params"));
        else if (!method && id) {
            int n = (int)json_num(id, -1);
            if (n == a->w->comp_id && a->w->comp_id) { a->w->comp_waiting = 0; got_items(a, json_get(m, "result")); }
            else if (n == a->w->def_id && a->w->def_id) { a->w->def_id = 0; got_definition(a, json_get(m, "result")); }
            if (json_num(id, -1) == 1 && lsp_ready(a->w->lsp)) {        /* just initialized: the files already open */
                for (int i = 0; i < a->w->ndocs; i++) lang_opened(a, a->w->docs[i]);
                app_status(a, DIAG_NONE, "%s is ready", server(a));
            }
        }
        json_free(m);
    }
    if (!lsp_alive(a->w->lsp)) {
        app_status(a, DIAG_WARNING, "%s stopped (see build/%s.log); completion is off", server(a), server(a));
        lsp_stop(a->w->lsp);
        a->w->lsp = NULL;
        for (int i = 0; i < a->w->ndocs; i++) { a->w->docs[i]->lsp_open = 0; clear_diags(a->w->docs[i]); }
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
    for (int i = 0; i < a->w->nback; i++) free(a->w->back[i].rel);
    for (int i = 0; i < a->w->ndocs; i++) clear_diags(a->w->docs[i]);
}
