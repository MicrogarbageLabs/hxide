/* edit.c -- see edit.h. Text is an array of lines; edits go through two primitives,
 * insert and delete, which also record what undo needs. */
#define _XOPEN_SOURCE 700
#include "edit.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { U_INS, U_DEL };

/* ---- lines ---------------------------------------------------------------------- */

static void line_reserve(eline *l, int n) {
    if (n + 1 <= l->cap) return;
    l->cap = (n + 1) * 2 > 16 ? (n + 1) * 2 : 16;
    l->s = xrealloc(l->s, (size_t)l->cap);
}

static void line_set(eline *l, const char *s, int n) {
    line_reserve(l, n);
    memcpy(l->s, s, (size_t)n);
    l->n = n;
    l->s[n] = 0;
}

static void lines_insert(editor *e, int at, int count) {      /* empty lines before `at` */
    if (e->n + count > e->cap) {
        e->cap = (e->n + count) * 2;
        e->l = xrealloc(e->l, sizeof *e->l * (size_t)e->cap);
    }
    memmove(e->l + at + count, e->l + at, sizeof *e->l * (size_t)(e->n - at));
    for (int i = 0; i < count; i++) { memset(&e->l[at + i], 0, sizeof *e->l); line_set(&e->l[at + i], "", 0); }
    e->n += count;
}

static void lines_remove(editor *e, int at, int count) {
    for (int i = 0; i < count; i++) free(e->l[at + i].s);
    memmove(e->l + at, e->l + at + count, sizeof *e->l * (size_t)(e->n - at - count));
    e->n -= count;
}

static void touched(editor *e, int line) {
    e->version++;
    if (e->dirty_from < 0 || line < e->dirty_from) e->dirty_from = line;
}

static epos clamp(const editor *e, epos p) {
    if (p.line < 0) p = (epos){ 0, 0 };
    if (p.line >= e->n) p = (epos){ e->n - 1, e->l[e->n - 1].n };
    if (p.col < 0) p.col = 0;
    if (p.col > e->l[p.line].n) p.col = e->l[p.line].n;
    return p;
}

static int pos_cmp(epos a, epos b) { return a.line != b.line ? a.line - b.line : a.col - b.col; }

/* the position after s, inserted at p */
static epos end_of(epos p, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n') { p.line++; p.col = 0; }
        else p.col++;
    }
    return p;
}

/* ---- the two primitives ---------------------------------------------------------------- */

static epos raw_insert(editor *e, epos at, const char *s, size_t n) {
    eline *l = &e->l[at.line];
    char *tail = xprintf("%.*s", l->n - at.col, l->s + at.col);
    int tailn = l->n - at.col;
    l->n = at.col;
    l->s[l->n] = 0;
    int line = at.line;
    size_t i = 0;
    for (;;) {
        size_t j = i;
        while (j < n && s[j] != '\n') j++;
        eline *cur = &e->l[line];
        line_reserve(cur, cur->n + (int)(j - i));
        memcpy(cur->s + cur->n, s + i, j - i);
        cur->n += (int)(j - i);
        cur->s[cur->n] = 0;
        if (j >= n) break;
        lines_insert(e, line + 1, 1);
        line++;
        i = j + 1;
    }
    eline *last = &e->l[line];
    int col = last->n;
    line_reserve(last, last->n + tailn);
    memcpy(last->s + last->n, tail, (size_t)tailn);
    last->n += tailn;
    last->s[last->n] = 0;
    free(tail);
    touched(e, at.line);
    return (epos){ line, col };
}

static char *raw_delete(editor *e, epos from, epos to, size_t *n) {
    buf b = { 0 };
    buf_add(&b, "", 0);
    for (int ln = from.line; ln <= to.line; ln++) {
        int a = ln == from.line ? from.col : 0, z = ln == to.line ? to.col : e->l[ln].n;
        buf_add(&b, e->l[ln].s + a, (size_t)(z - a));
        if (ln < to.line) buf_add(&b, "\n", 1);
    }
    eline *f = &e->l[from.line], *t = &e->l[to.line];
    int keep = t->n - to.col;
    char *tail = xprintf("%.*s", keep, t->s + to.col);
    f->n = from.col;
    line_reserve(f, f->n + keep);
    memcpy(f->s + f->n, tail, (size_t)keep);
    f->n += keep;
    f->s[f->n] = 0;
    free(tail);
    if (to.line > from.line) lines_remove(e, from.line + 1, to.line - from.line);
    touched(e, from.line);
    *n = b.n;
    return b.s;
}

/* ---- undo ---------------------------------------------------------------------------- */

static void record(editor *e, int kind, epos at, const char *s, size_t n, epos cur, epos anchor) {
    for (int i = e->nundo; i < e->redo_top; i++) free(e->undo[i].text);   /* a new edit ends redo */
    if (e->saved_undo > e->nundo) e->saved_undo = -1;   /* the saved text was up there */
    e->redo_top = e->nundo;
    if (e->nundo == e->capundo) {
        e->capundo = e->capundo ? e->capundo * 2 : 64;
        e->undo = xrealloc(e->undo, sizeof *e->undo * (size_t)e->capundo);
    }
    eundo *u = &e->undo[e->nundo++];
    u->kind = kind; u->at = at; u->n = n; u->cur = cur; u->anchor = anchor; u->group = e->group;
    u->text = xmalloc(n + 1);
    memcpy(u->text, s, n);
    u->text[n] = 0;
    e->redo_top = e->nundo;
}

static void begin(editor *e, int typing) {
    if (!(typing && e->typing)) e->group++;
    e->typing = typing;
}

static epos ins(editor *e, epos at, const char *s, size_t n) {
    if (!n) return at;
    record(e, U_INS, at, s, n, e->cur, e->anchor);
    return raw_insert(e, at, s, n);
}

static void del(editor *e, epos from, epos to) {
    if (!pos_cmp(from, to)) return;
    epos c = e->cur, a = e->anchor;
    size_t n;
    char *t = raw_delete(e, from, to, &n);
    record(e, U_DEL, from, t, n, c, a);
    free(t);
}

static void delete_sel(editor *e) {
    epos f, t;
    ed_sel_range(e, &f, &t);
    del(e, f, t);
    e->cur = e->anchor = f;
}

int ed_undo(editor *e) {
    if (!e->nundo) return 0;
    int g = e->undo[e->nundo - 1].group;
    epos cur = e->cur, anchor = e->anchor;
    while (e->nundo && e->undo[e->nundo - 1].group == g) {
        eundo *u = &e->undo[--e->nundo];
        if (u->kind == U_INS) { size_t n; free(raw_delete(e, u->at, end_of(u->at, u->text, u->n), &n)); }
        else raw_insert(e, u->at, u->text, u->n);
        cur = u->cur; anchor = u->anchor;
    }
    e->cur = clamp(e, cur); e->anchor = clamp(e, anchor);
    e->typing = 0; e->want_vis = -1;
    return 1;
}

int ed_redo(editor *e) {
    if (e->nundo >= e->redo_top) return 0;
    int g = e->undo[e->nundo].group;
    epos at = e->cur;
    while (e->nundo < e->redo_top && e->undo[e->nundo].group == g) {
        eundo *u = &e->undo[e->nundo++];
        if (u->kind == U_INS) at = raw_insert(e, u->at, u->text, u->n);
        else { size_t n; free(raw_delete(e, u->at, end_of(u->at, u->text, u->n), &n)); at = u->at; }
    }
    e->cur = e->anchor = clamp(e, at);
    e->typing = 0; e->want_vis = -1;
    return 1;
}

void ed_break_typing(editor *e) { e->typing = 0; }

/* ---- whole text ----------------------------------------------------------------------- */

void ed_init(editor *e) {
    memset(e, 0, sizeof *e);
    e->tab = 4;
    strcpy(e->indent, "    ");
    e->want_vis = -1;
    e->dirty_from = 0;
    lines_insert(e, 0, 1);
}

static void guess_indent(editor *e) {
    int tabs = 0, spaced = 0, g = 0;
    for (int i = 0; i < e->n && i < 2000; i++) {
        const char *s = e->l[i].s;
        if (s[0] == '\t') { tabs++; continue; }
        int k = 0;
        while (s[k] == ' ') k++;
        if (!k || !s[k] || s[k] == '*') continue;     /* blank, or a block comment's star */
        spaced++;
        int a = g, b = k;
        while (b) { int t = a % b; a = b; b = t; }
        g = a;
    }
    if (tabs > spaced) strcpy(e->indent, "\t");
    else if (g == 2 || g == 3 || g == 4 || g == 8) { memset(e->indent, ' ', (size_t)g); e->indent[g] = 0; }
}

void ed_set_text(editor *e, const char *s, size_t n) {
    for (int i = 0; i < e->n; i++) free(e->l[i].s);
    e->n = 0;
    lines_insert(e, 0, 1);
    e->crlf = 0;
    for (size_t i = 0; i + 1 < n; i++) if (s[i] == '\r' && s[i + 1] == '\n') { e->crlf = 1; break; }
    char *clean = xmalloc(n + 1);
    size_t m = 0;
    for (size_t i = 0; i < n; i++) if (!(s[i] == '\r' && i + 1 < n && s[i + 1] == '\n')) clean[m++] = s[i];
    raw_insert(e, (epos){ 0, 0 }, clean, m);
    free(clean);
    e->cur = e->anchor = (epos){ 0, 0 };
    for (int i = 0; i < e->nundo || i < e->redo_top; i++) free(e->undo[i].text);
    e->nundo = e->redo_top = 0;
    e->typing = 0;
    e->want_vis = -1;
    e->dirty_from = 0;
    e->version++;
    e->saved_undo = 0;
    guess_indent(e);
}

int ed_load(editor *e, const char *path) {
    size_t n;
    char *t = read_file(path, &n);
    if (!t) return -1;
    e->binary = memchr(t, 0, n) != NULL;
    ed_set_text(e, e->binary ? "" : t, e->binary ? 0 : n);
    free(t);
    return 0;
}

char *ed_text(const editor *e, size_t *n) {
    buf b = { 0 };
    buf_add(&b, "", 0);
    for (int i = 0; i < e->n; i++) {
        buf_add(&b, e->l[i].s, (size_t)e->l[i].n);
        if (i + 1 < e->n) buf_add(&b, e->crlf ? "\r\n" : "\n", e->crlf ? 2 : 1);
    }
    if (n) *n = b.n;
    return b.s;
}

int ed_save(editor *e, const char *path) {
    if (e->binary) return -1;
    size_t n;
    char *t = ed_text(e, &n);
    struct stat st;
    int had = stat(path, &st) == 0;
    char *tmp = xprintf("%s.hxide-save", path);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(t, 1, n, f) == n;
    if (f) ok &= fclose(f) == 0;
    if (ok && had) chmod(tmp, st.st_mode & 07777);       /* keep its permissions */
    ok = ok && rename(tmp, path) == 0;
    if (!ok) remove(tmp);
    free(tmp);
    free(t);
    if (ok) { e->saved_undo = e->nundo; e->typing = 0; }   /* typing after a save is a new step */
    return ok ? 0 : -1;
}

void ed_free(editor *e) {
    for (int i = 0; i < e->n; i++) free(e->l[i].s);
    for (int i = 0; i < e->redo_top; i++) free(e->undo[i].text);
    free(e->l);
    free(e->undo);
    memset(e, 0, sizeof *e);
}

int ed_modified(const editor *e) { return e->nundo != e->saved_undo; }

/* ---- selection ----------------------------------------------------------------------------- */

int ed_has_sel(const editor *e) { return pos_cmp(e->cur, e->anchor) != 0; }

void ed_sel_range(const editor *e, epos *f, epos *t) {
    if (pos_cmp(e->cur, e->anchor) < 0) { *f = e->cur; *t = e->anchor; }
    else { *f = e->anchor; *t = e->cur; }
}

char *ed_sel_text(const editor *e, size_t *n) {
    epos f, t;
    ed_sel_range(e, &f, &t);
    buf b = { 0 };
    buf_add(&b, "", 0);
    for (int ln = f.line; ln <= t.line; ln++) {
        int a = ln == f.line ? f.col : 0, z = ln == t.line ? t.col : e->l[ln].n;
        buf_add(&b, e->l[ln].s + a, (size_t)(z - a));
        if (ln < t.line) buf_add(&b, "\n", 1);
    }
    if (n) *n = b.n;
    return b.s;
}

void ed_set_cursor(editor *e, epos p, int extend) {
    e->cur = clamp(e, p);
    if (!extend) e->anchor = e->cur;
    e->want_vis = -1;
    e->typing = 0;
}

void ed_select_all(editor *e) {
    e->anchor = (epos){ 0, 0 };
    e->cur = (epos){ e->n - 1, e->l[e->n - 1].n };
    e->typing = 0;
}

static int word_ch(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

void ed_select_word(editor *e, epos at) {
    at = clamp(e, at);
    const eline *l = &e->l[at.line];
    int a = at.col, z = at.col;
    if (a < l->n && !word_ch((unsigned char)l->s[a]) && a > 0 && word_ch((unsigned char)l->s[a - 1])) a--, z--;
    if (z < l->n && word_ch((unsigned char)l->s[z])) {
        while (a > 0 && word_ch((unsigned char)l->s[a - 1])) a--;
        while (z < l->n && word_ch((unsigned char)l->s[z])) z++;
    } else if (z < l->n) z++;
    e->anchor = (epos){ at.line, a };
    e->cur = (epos){ at.line, z };
    e->typing = 0;
}

void ed_select_line(editor *e, int line) {
    line = line < 0 ? 0 : line >= e->n ? e->n - 1 : line;
    e->anchor = (epos){ line, 0 };
    e->cur = line + 1 < e->n ? (epos){ line + 1, 0 } : (epos){ line, e->l[line].n };
    e->typing = 0;
}

/* ---- columns ------------------------------------------------------------------------------ */

int ed_vis_col(const editor *e, int line, int col) {
    const eline *l = &e->l[line];
    int v = 0;
    for (int i = 0; i < col && i < l->n; i++) {
        unsigned char c = (unsigned char)l->s[i];
        if (c == '\t') v += e->tab - v % e->tab;
        else if ((c & 0xC0) != 0x80) v++;
    }
    return v;
}

int ed_col_at_vis(const editor *e, int line, int vis) {
    const eline *l = &e->l[line];
    int v = 0;
    for (int i = 0; i < l->n; i++) {
        unsigned char c = (unsigned char)l->s[i];
        if ((c & 0xC0) == 0x80) continue;
        int w = c == '\t' ? e->tab - v % e->tab : 1;
        if (vis < v + (w + 1) / 2) return i;          /* nearer this character's left edge */
        v += w;
    }
    return l->n;
}

/* ---- moving --------------------------------------------------------------------------------- */

static int prev_cp(const eline *l, int col) {
    if (col <= 0) return 0;
    col--;
    while (col > 0 && ((unsigned char)l->s[col] & 0xC0) == 0x80) col--;
    return col;
}

static int next_cp(const eline *l, int col) {
    if (col >= l->n) return l->n;
    col++;
    while (col < l->n && ((unsigned char)l->s[col] & 0xC0) == 0x80) col++;
    return col;
}

static epos word_left(const editor *e, epos p) {
    if (p.col == 0) return p.line > 0 ? (epos){ p.line - 1, e->l[p.line - 1].n } : p;
    const char *s = e->l[p.line].s;
    int c = p.col;
    while (c > 0 && isspace((unsigned char)s[c - 1])) c--;
    if (c > 0 && word_ch((unsigned char)s[c - 1])) while (c > 0 && word_ch((unsigned char)s[c - 1])) c--;
    else if (c > 0) c--;
    return (epos){ p.line, c };
}

static epos word_right(const editor *e, epos p) {
    const eline *l = &e->l[p.line];
    if (p.col >= l->n) return p.line + 1 < e->n ? (epos){ p.line + 1, 0 } : p;
    int c = p.col;
    if (word_ch((unsigned char)l->s[c])) while (c < l->n && word_ch((unsigned char)l->s[c])) c++;
    else if (!isspace((unsigned char)l->s[c])) c++;
    while (c < l->n && isspace((unsigned char)l->s[c])) c++;
    return (epos){ p.line, c };
}

void ed_move(editor *e, int how, int extend) {
    epos p = e->cur;
    int keep_want = 0;
    if (!extend && ed_has_sel(e) && (how == M_LEFT || how == M_RIGHT)) {   /* collapse to that side */
        epos f, t;
        ed_sel_range(e, &f, &t);
        ed_set_cursor(e, how == M_LEFT ? f : t, 0);
        return;
    }
    const eline *l = &e->l[p.line];
    switch (how) {
    case M_LEFT:  p = p.col > 0 ? (epos){ p.line, prev_cp(l, p.col) } : p.line > 0 ? (epos){ p.line - 1, e->l[p.line - 1].n } : p; break;
    case M_RIGHT: p = p.col < l->n ? (epos){ p.line, next_cp(l, p.col) } : p.line + 1 < e->n ? (epos){ p.line + 1, 0 } : p; break;
    case M_WORD_LEFT: p = word_left(e, p); break;
    case M_WORD_RIGHT: p = word_right(e, p); break;
    case M_HOME: {                                    /* the first non-blank, then column 0 */
        int k = 0;
        while (k < l->n && (l->s[k] == ' ' || l->s[k] == '\t')) k++;
        p.col = p.col == k ? 0 : k;
        break;
    }
    case M_END: p.col = l->n; break;
    case M_DOC_START: p = (epos){ 0, 0 }; break;
    case M_DOC_END: p = (epos){ e->n - 1, e->l[e->n - 1].n }; break;
    case M_UP: case M_DOWN: ed_move_lines(e, how == M_UP ? -1 : 1, extend); return;
    }
    e->cur = clamp(e, p);
    if (!extend) e->anchor = e->cur;
    if (!keep_want) e->want_vis = -1;
    e->typing = 0;
}

void ed_move_lines(editor *e, int lines, int extend) {
    if (e->want_vis < 0) e->want_vis = ed_vis_col(e, e->cur.line, e->cur.col);
    int line = e->cur.line + lines;
    if (line < 0) { e->cur = (epos){ 0, 0 }; }
    else if (line >= e->n) { e->cur = (epos){ e->n - 1, e->l[e->n - 1].n }; }
    else e->cur = (epos){ line, ed_col_at_vis(e, line, e->want_vis) };
    if (!extend) e->anchor = e->cur;
    e->typing = 0;
}

/* ---- editing --------------------------------------------------------------------------------- */

void ed_insert(editor *e, const char *s, size_t n) {
    int typing = n > 0 && n <= 4 && !memchr(s, '\n', n);
    /* a step starts at a space (which goes with the word after it) or over a selection */
    if (typing && (ed_has_sel(e) || (e->typing && (s[0] == ' ' || s[0] == '\t')))) e->typing = 0;
    begin(e, typing);
    if (ed_has_sel(e)) delete_sel(e);
    e->cur = e->anchor = ins(e, e->cur, s, n);
    e->want_vis = -1;
}

void ed_paste(editor *e, const char *s, size_t n) {
    char *clean = xmalloc(n + 1);
    size_t m = 0;
    for (size_t i = 0; i < n; i++) if (!(s[i] == '\r' && i + 1 < n && s[i + 1] == '\n')) clean[m++] = s[i];
    begin(e, 0);
    if (ed_has_sel(e)) delete_sel(e);
    e->cur = e->anchor = ins(e, e->cur, clean, m);
    free(clean);
    e->want_vis = -1;
    e->typing = 0;
}

void ed_newline(editor *e) {
    begin(e, 0);
    if (ed_has_sel(e)) delete_sel(e);
    const eline *l = &e->l[e->cur.line];
    int k = 0;
    while (k < l->n && k < e->cur.col && (l->s[k] == ' ' || l->s[k] == '\t')) k++;
    int b = e->cur.col;
    while (b > 0 && (l->s[b - 1] == ' ' || l->s[b - 1] == '\t')) b--;
    int open = b > 0 && (l->s[b - 1] == '{' || l->s[b - 1] == '(' || l->s[b - 1] == '[');
    int a = e->cur.col;
    while (a < l->n && (l->s[a] == ' ' || l->s[a] == '\t')) a++;
    int close = open && a < l->n && (l->s[a] == '}' || l->s[a] == ')' || l->s[a] == ']');
    buf in = { 0 };
    buf_add(&in, "\n", 1);
    buf_add(&in, l->s, (size_t)k);
    if (open) buf_adds(&in, e->indent);
    if (e->cur.col < a) del(e, e->cur, (epos){ e->cur.line, a });   /* the blanks after the cursor go */
    epos at = ins(e, e->cur, in.s, in.n);
    if (close) {                                      /* {|} becomes three lines, the cursor in the middle */
        buf tail = { 0 };
        buf_add(&tail, "\n", 1);
        buf_add(&tail, e->l[at.line - 1].s, (size_t)k);
        ins(e, at, tail.s, tail.n);
        buf_free(&tail);
    }
    e->cur = e->anchor = at;
    buf_free(&in);
    e->want_vis = -1;
    e->typing = 0;
}

static int indent_width(const editor *e) { return e->indent[0] == '\t' ? e->tab : (int)strlen(e->indent); }

void ed_backspace(editor *e, int word) {
    begin(e, 0);
    if (ed_has_sel(e)) { delete_sel(e); return; }
    epos p = e->cur, from;
    const eline *l = &e->l[p.line];
    if (word) from = word_left(e, p);
    else if (p.col == 0) from = p.line > 0 ? (epos){ p.line - 1, e->l[p.line - 1].n } : p;
    else {
        int blanks = 1;
        for (int i = 0; i < p.col; i++) if (l->s[i] != ' ') { blanks = 0; break; }
        if (blanks && e->indent[0] == ' ') {         /* soft tabs: back to the previous stop */
            int w = indent_width(e), to = (p.col - 1) / w * w;
            from = (epos){ p.line, to };
        } else from = (epos){ p.line, prev_cp(l, p.col) };
    }
    del(e, from, p);
    e->cur = e->anchor = from;
    e->want_vis = -1;
}

void ed_delete(editor *e, int word) {
    begin(e, 0);
    if (ed_has_sel(e)) { delete_sel(e); return; }
    epos p = e->cur, to;
    const eline *l = &e->l[p.line];
    if (word) to = word_right(e, p);
    else if (p.col >= l->n) to = p.line + 1 < e->n ? (epos){ p.line + 1, 0 } : p;
    else to = (epos){ p.line, next_cp(l, p.col) };
    del(e, p, to);
    e->want_vis = -1;
}

static void line_span(const editor *e, int *first, int *last) {
    epos f, t;
    ed_sel_range(e, &f, &t);
    *first = f.line;
    *last = t.line > f.line && t.col == 0 ? t.line - 1 : t.line;
}

void ed_tab(editor *e, int outdent) {
    begin(e, 0);
    int multi = ed_has_sel(e) && e->cur.line != e->anchor.line;
    if (!multi && !outdent) {
        if (ed_has_sel(e)) delete_sel(e);
        if (e->indent[0] == '\t') e->cur = e->anchor = ins(e, e->cur, "\t", 1);
        else {
            int w = indent_width(e), v = ed_vis_col(e, e->cur.line, e->cur.col);
            char sp[16];
            int k = w - v % w;
            memset(sp, ' ', (size_t)k);
            e->cur = e->anchor = ins(e, e->cur, sp, (size_t)k);
        }
        e->want_vis = -1;
        return;
    }
    int first, last;
    line_span(e, &first, &last);
    epos c = e->cur, a = e->anchor;
    for (int ln = first; ln <= last; ln++) {
        const eline *l = &e->l[ln];
        int delta = 0;
        if (!outdent) {
            if (!l->n) continue;                      /* blank lines stay blank */
            ins(e, (epos){ ln, 0 }, e->indent, strlen(e->indent));
            delta = (int)strlen(e->indent);
        } else {
            int k = 0, w = indent_width(e);
            if (l->n && l->s[0] == '\t') k = 1;
            else while (k < l->n && k < w && l->s[k] == ' ') k++;
            del(e, (epos){ ln, 0 }, (epos){ ln, k });
            delta = -k;
        }
        if (c.line == ln) c.col = c.col + delta < 0 ? 0 : c.col + delta;
        if (a.line == ln) a.col = a.col + delta < 0 ? 0 : a.col + delta;
    }
    e->cur = clamp(e, c); e->anchor = clamp(e, a);
    e->want_vis = -1;
}

void ed_toggle_comment(editor *e, const char *prefix) {
    begin(e, 0);
    int first, last;
    line_span(e, &first, &last);
    char bare[16];
    snprintf(bare, sizeof bare, "%s", prefix);
    size_t bn = strlen(bare);
    while (bn && bare[bn - 1] == ' ') bare[--bn] = 0;  /* "// " is also found as "//" */
    int all = 1, min = 1 << 30;
    for (int ln = first; ln <= last; ln++) {
        const eline *l = &e->l[ln];
        int k = 0;
        while (k < l->n && (l->s[k] == ' ' || l->s[k] == '\t')) k++;
        if (k == l->n) continue;
        if (k < min) min = k;
        if (strncmp(l->s + k, bare, bn)) all = 0;
    }
    if (min == 1 << 30) return;
    epos c = e->cur, a = e->anchor;
    for (int ln = first; ln <= last; ln++) {
        const eline *l = &e->l[ln];
        int k = 0;
        while (k < l->n && (l->s[k] == ' ' || l->s[k] == '\t')) k++;
        if (k == l->n) continue;
        int delta;
        if (all) {
            int len = (int)bn + (!strncmp(l->s + k, prefix, strlen(prefix)) ? (int)(strlen(prefix) - bn) : 0);
            del(e, (epos){ ln, k }, (epos){ ln, k + len });
            delta = -len;
            if (c.line == ln && c.col > k) c.col = c.col + delta < k ? k : c.col + delta;
            if (a.line == ln && a.col > k) a.col = a.col + delta < k ? k : a.col + delta;
        } else {
            ins(e, (epos){ ln, min }, prefix, strlen(prefix));
            delta = (int)strlen(prefix);
            if (c.line == ln && c.col >= min) c.col += delta;
            if (a.line == ln && a.col >= min) a.col += delta;
        }
    }
    e->cur = clamp(e, c); e->anchor = clamp(e, a);
    e->want_vis = -1;
}

/* ---- finding -------------------------------------------------------------------------------- */

static int match_at(const eline *l, int col, const char *needle, size_t nn, int flags) {
    if (col + (int)nn > l->n) return 0;
    if (flags & FIND_CASE) { if (memcmp(l->s + col, needle, nn)) return 0; }
    else for (size_t i = 0; i < nn; i++)
        if (tolower((unsigned char)l->s[col + (int)i]) != tolower((unsigned char)needle[i])) return 0;
    if (flags & FIND_WORD) {
        if (col > 0 && word_ch((unsigned char)l->s[col - 1])) return 0;
        if (col + (int)nn < l->n && word_ch((unsigned char)l->s[col + (int)nn])) return 0;
    }
    return 1;
}

int ed_find_at(const editor *e, int line, int from, const char *needle, int flags) {
    size_t nn = strlen(needle);
    if (!nn || line < 0 || line >= e->n) return -1;
    const eline *l = &e->l[line];
    for (int c = from < 0 ? 0 : from; c + (int)nn <= l->n; c++) if (match_at(l, c, needle, nn, flags)) return c;
    return -1;
}

int ed_find(editor *e, const char *needle, int flags) {
    size_t nn = strlen(needle);
    if (!nn || strchr(needle, '\n')) return -1;
    epos f, t;
    ed_sel_range(e, &f, &t);
    if (!(flags & FIND_BACK)) {
        for (int k = 0; k <= e->n; k++) {             /* every line once, wrapping, then the start line's start */
            int ln = (t.line + k) % e->n;
            int from = k == 0 ? t.col : 0;
            int c = ed_find_at(e, ln, from, needle, flags);
            if (k == e->n && c >= t.col) c = -1;
            if (c >= 0) { e->anchor = (epos){ ln, c }; e->cur = (epos){ ln, c + (int)nn }; e->typing = 0; return 0; }
        }
    } else {
        for (int k = 0; k <= e->n; k++) {
            int ln = ((f.line - k) % e->n + e->n) % e->n;
            const eline *l = &e->l[ln];
            int last = -1;
            for (int c = 0; c + (int)nn <= l->n; c++) {
                if (k == 0 && c + (int)nn > f.col) break;
                if (k == e->n && c < f.col) continue;
                if (match_at(l, c, needle, nn, flags)) last = c;
            }
            if (last >= 0) { e->anchor = (epos){ ln, last }; e->cur = (epos){ ln, last + (int)nn }; e->typing = 0; return 0; }
        }
    }
    return -1;
}

int ed_replace(editor *e, const char *needle, const char *with, int flags) {
    size_t nn = strlen(needle);
    epos f, t;
    ed_sel_range(e, &f, &t);
    if (nn && f.line == t.line && t.col - f.col == (int)nn && match_at(&e->l[f.line], f.col, needle, nn, flags)) {
        begin(e, 0);
        delete_sel(e);
        e->cur = e->anchor = ins(e, e->cur, with, strlen(with));
    }
    return ed_find(e, needle, flags & ~FIND_BACK);
}

int ed_replace_spans(editor *e, const epos *at, const int *len, int n, const char *with) {
    size_t wn = strlen(with);
    int count = 0;
    begin(e, 0);
    for (int i = n - 1; i >= 0; i--) {                 /* from the end: earlier places don't move */
        epos p = at[i];
        if (p.line < 0 || p.line >= e->n || p.col < 0 || p.col + len[i] > e->l[p.line].n) continue;
        del(e, p, (epos){ p.line, p.col + len[i] });
        ins(e, p, with, wn);
        count++;
    }
    e->cur = e->anchor = clamp(e, e->cur);
    e->typing = 0;
    return count;
}

int ed_replace_all(editor *e, const char *needle, const char *with, int flags) {
    size_t nn = strlen(needle), wn = strlen(with);
    if (!nn || strchr(needle, '\n')) return 0;
    begin(e, 0);
    int count = 0;
    for (int ln = 0; ln < e->n; ln++) {
        int c = 0;
        while ((c = ed_find_at(e, ln, c, needle, flags)) >= 0) {
            del(e, (epos){ ln, c }, (epos){ ln, c + (int)nn });
            ins(e, (epos){ ln, c }, with, wn);
            c += (int)wn;
            count++;
        }
    }
    e->cur = e->anchor = clamp(e, e->cur);
    e->typing = 0;
    return count;
}
