/* symidx.c -- the project's symbols, read from the C a token at a time (see symidx.h). */
#include "symidx.h"
#include "model.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>

/* ---- tokens ------------------------------------------------------------------------------ */

enum { T_ID = 1, T_PUNCT, T_STR, T_NUM, T_CHR };
typedef struct { int kind; const char *s; int n, line, col, bol; } tok;   /* bol: first on its line */
typedef struct { const char *p, *end, *line_start; int line, bol; } lexer;

static int id_start(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
static int id_char(unsigned char c) { return id_start(c) || (c >= '0' && c <= '9'); }
static int digit(unsigned char c) { return c >= '0' && c <= '9'; }

static void lex_init(lexer *L, const char *s, size_t n) { L->p = L->line_start = s; L->end = s + n; L->line = 0; L->bol = 1; }

static void newline(lexer *L) { L->line++; L->line_start = L->p; }

static void quoted(lexer *L, char q) {             /* past the closing quote, or to the end of the line */
    L->p++;
    while (L->p < L->end && *L->p != q && *L->p != '\n') {
        if (*L->p == '\\' && L->p + 1 < L->end) {
            L->p++;
            if (*L->p == '\n') { L->p++; newline(L); continue; }
        }
        L->p++;
    }
    if (L->p < L->end && *L->p == q) L->p++;
}

static int lex(lexer *L, tok *t) {
    for (;;) {
        if (L->p >= L->end) return 0;
        unsigned char c = (unsigned char)*L->p;
        if (c == '\n') { L->p++; newline(L); L->bol = 1; continue; }
        if (c == '\\' && L->p + 1 < L->end && (L->p[1] == '\n' || (L->p[1] == '\r' && L->p + 2 < L->end && L->p[2] == '\n'))) {
            L->p += L->p[1] == '\r' ? 3 : 2;           /* a continued line: still the same one */
            newline(L);
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') { L->p++; continue; }
        if (c == '/' && L->p + 1 < L->end && L->p[1] == '/') {
            while (L->p < L->end && *L->p != '\n') L->p++;
            continue;
        }
        if (c == '/' && L->p + 1 < L->end && L->p[1] == '*') {
            L->p += 2;
            while (L->p < L->end && !(*L->p == '*' && L->p + 1 < L->end && L->p[1] == '/')) {
                if (*L->p == '\n') { L->p++; newline(L); } else L->p++;
            }
            L->p = L->p < L->end ? L->p + 2 : L->end;
            continue;
        }
        t->s = L->p;
        t->line = L->line;
        t->col = (int)(L->p - L->line_start);
        t->bol = L->bol;
        L->bol = 0;
        if (id_start(c)) {
            while (L->p < L->end && id_char((unsigned char)*L->p)) L->p++;
            t->kind = T_ID;
        } else if (digit(c) || (c == '.' && L->p + 1 < L->end && digit((unsigned char)L->p[1]))) {
            while (L->p < L->end) {
                unsigned char d = (unsigned char)*L->p;
                if ((d == '+' || d == '-') && strchr("eEpP", L->p[-1])) L->p++;
                else if (id_char(d) || d == '.') L->p++;
                else if (d == '\'' && L->p + 1 < L->end && id_char((unsigned char)L->p[1])) L->p++;   /* 1'000 */
                else break;
            }
            t->kind = T_NUM;
        } else if (c == '"' || c == '\'') {
            quoted(L, (char)c);
            t->kind = c == '"' ? T_STR : T_CHR;
        } else {
            L->p++;
            t->kind = T_PUNCT;
        }
        t->n = (int)(L->p - t->s);
        return 1;
    }
}

static int is(const tok *t, const char *s) { return (int)strlen(s) == t->n && !memcmp(t->s, s, (size_t)t->n); }
static int punct(const tok *t, char c) { return t->kind == T_PUNCT && t->s[0] == c; }

/* never a name */
static const char *const keywords[] = {
    "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
    "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed",
    "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while",
    "_Bool", "_Complex", "_Atomic", "_Thread_local", "_Noreturn", "_Alignas", "_Alignof", "_Generic",
    "_Static_assert", "__inline", "__inline__", "__restrict", "__restrict__", "__extension__", "__const",
    "__volatile__", "__thread", "bool", "class", "namespace", "template", "typename", "using", "public",
    "private", "protected", "virtual", "operator", "new", "delete", "friend", "constexpr", "noexcept",
    "override", "final", "explicit", "mutable", "static_assert", "thread_local", "decltype", "nullptr",
    "this", "throw", "try", "catch", NULL
};

static int keyword(const tok *t) {
    for (int i = 0; keywords[i]; i++) if (is(t, keywords[i])) return 1;
    return 0;
}

static int name_tok(const tok *t) { return t->kind == T_ID && !keyword(t); }

static int agg_kind(const tok *t) {
    return is(t, "struct") ? SYM_STRUCT : is(t, "union") ? SYM_UNION : is(t, "enum") ? SYM_ENUM : is(t, "class") ? SYM_CLASS : 0;
}

/* a group to leave out: __attribute__((...)), __declspec(...), asm("...") */
static int skip_group(const tok *t) {
    return is(t, "__attribute__") || is(t, "__attribute") || is(t, "__declspec") || is(t, "__asm__") ||
           is(t, "__asm") || is(t, "asm") || is(t, "_Alignas") || is(t, "alignas");
}

/* ---- the index ------------------------------------------------------------------------------ */

void sx_init(symidx *x) { memset(x, 0, sizeof *x); }

static void drop_syms(symidx *x, int file) {
    int j = 0;
    for (int i = 0; i < x->nsyms; i++) {
        if (x->syms[i].file == file) { free(x->syms[i].name); continue; }
        x->syms[j++] = x->syms[i];
    }
    x->nsyms = j;
}

void sx_free(symidx *x) {
    for (int i = 0; i < x->nsyms; i++) free(x->syms[i].name);
    for (int i = 0; i < x->nfiles; i++) { free(x->files[i].path); sv_free(&x->files[i].includes); }
    free(x->syms);
    free(x->files);
    sx_init(x);
}

int sx_file(const symidx *x, const char *path) {
    for (int i = 0; i < x->nfiles; i++) if (!strcmp(x->files[i].path, path)) return i;
    return -1;
}

void sx_drop(symidx *x, const char *path) {
    int i = sx_file(x, path);
    if (i < 0) return;
    drop_syms(x, i);
    free(x->files[i].path);
    sv_free(&x->files[i].includes);
    int last = --x->nfiles;
    if (i != last) {                                   /* the last file takes its place */
        x->files[i] = x->files[last];
        for (int k = 0; k < x->nsyms; k++) if (x->syms[k].file == last) x->syms[k].file = i;
    }
}

static void add(symidx *x, int file, const tok *t, int kind, int def) {
    if (x->nsyms == x->capsyms) {
        x->capsyms = x->capsyms ? x->capsyms * 2 : 256;
        x->syms = realloc(x->syms, sizeof *x->syms * (size_t)x->capsyms);
    }
    char *name = malloc((size_t)t->n + 1);
    memcpy(name, t->s, (size_t)t->n);
    name[t->n] = 0;
    x->syms[x->nsyms++] = (sym){ name, kind, def, t->line, t->col, file };
}

/* ---- reading a file ------------------------------------------------------------------------- */

#define MAX_TOKS  512      /* of one file-scope statement; the rest is ignored */
#define MAX_DEPTH 64

enum { B_SKIP = 1, B_SKIPC, B_AGG, B_ENUM, B_NS };   /* SKIPC: an initializer: the statement goes on after it */

typedef struct {
    symidx *x;
    int     file;
    lexer   L;
    tok     st[MAX_TOKS];          /* the statement so far */
    int     n, body_end, paren;    /* body_end: where a struct's or enum's { } was, -1 none */
    int     stack[MAX_DEPTH], depth;
    int     enum_prev, enum_paren; /* an enumerator follows { or , */
} scan;

static void clear(scan *s) { s->n = 0; s->body_end = -1; s->paren = 0; }

static int peek(scan *s, tok *t) {                    /* the next token on the same (logical) line */
    lexer save = s->L;
    if (lex(&s->L, t) && !t->bol) return 1;
    s->L = save;
    return 0;
}

static void preprocessor(scan *s) {
    tok t, u;
    if (!peek(s, &t)) return;
    if (is(&t, "define") && peek(s, &u) && u.kind == T_ID) add(s->x, s->file, &u, SYM_MACRO, 1);
    else if ((is(&t, "include") || is(&t, "include_next") || is(&t, "import")) && peek(s, &u)) {
        const char *end = NULL;
        if (u.kind == T_STR) end = u.s + u.n;
        else if (punct(&u, '<')) for (const char *p = u.s; p < s->L.end && *p != '\n'; p++) if (*p == '>') { end = p + 1; break; }
        if (end) {
            char *inc = malloc((size_t)(end - u.s) + 1);
            memcpy(inc, u.s, (size_t)(end - u.s));
            inc[end - u.s] = 0;
            sv_push_own(&s->x->files[s->file].includes, inc);
        }
    }
    while (peek(s, &t)) {}                             /* the rest of the directive */
}

static int has(const scan *s, int from, int to, const char *word) {
    for (int i = from; i < to; i++) if (is(&s->st[i], word)) return 1;
    return 0;
}

/* one declarator of a statement that ended with ; -- st[a..b) */
static void declarator(scan *s, int a, int b, int first, int is_typedef, int is_extern) {
    int depth = 0, q = -1;
    for (int i = a; i < b; i++) {                      /* up to a top-level =, and the first top-level ( */
        const tok *t = &s->st[i];
        if (punct(t, '(') || punct(t, '[')) { if (!depth && punct(t, '(') && q < 0) q = i; depth++; }
        else if (punct(t, ')') || punct(t, ']')) depth -= depth > 0;
        else if (punct(t, '=') && !depth) { b = i; break; }
    }
    if (q >= b) q = -1;
    const tok *name = NULL;
    int kind, def;
    if (q >= 0 && q + 1 < b && (punct(&s->st[q + 1], '*') || punct(&s->st[q + 1], '&') || punct(&s->st[q + 1], '^'))) {
        int j = q + 1;                                 /* (*name)(...): a pointer to a function */
        while (j < b && (s->st[j].kind == T_PUNCT || keyword(&s->st[j]))) j++;
        if (j < b && name_tok(&s->st[j])) name = &s->st[j];
        kind = is_typedef ? SYM_TYPEDEF : SYM_VAR;
        def = is_typedef || !is_extern;
    } else if (q >= 0) {                               /* name(...): a function */
        if (q - 1 >= a && name_tok(&s->st[q - 1]) && !(first && q - 1 == 0)) name = &s->st[q - 1];
        kind = is_typedef ? SYM_TYPEDEF : SYM_FUNC;
        def = is_typedef;
    } else {                                           /* the last name outside [ ] */
        depth = 0;
        for (int i = a; i < b; i++) {
            const tok *t = &s->st[i];
            if (punct(t, '[') || punct(t, '(')) depth++;
            else if (punct(t, ']') || punct(t, ')')) depth -= depth > 0;
            else if (!depth && name_tok(t) && !(i > a && agg_kind(&s->st[i - 1]))) name = t;
        }
        if (first && b - a == 1 && !is_typedef) name = NULL;   /* FOO; */
        kind = is_typedef ? SYM_TYPEDEF : SYM_VAR;
        def = is_typedef || !is_extern;
    }
    if (name) add(s->x, s->file, name, kind, def);
}

static void statement(scan *s) {                      /* ended with ; at file scope */
    int n = s->n;
    if (!n) return;
    const tok *t0 = &s->st[0];
    if (is(t0, "using") || is(t0, "template") || is(t0, "static_assert") || is(t0, "_Static_assert") || is(t0, "friend")) return;
    if (s->body_end < 0 && n == 2 && agg_kind(t0) && name_tok(&s->st[1])) {   /* struct s; */
        add(s->x, s->file, &s->st[1], agg_kind(t0), 0);
        return;
    }
    int start = s->body_end >= 0 ? s->body_end : 0;
    int is_typedef = has(s, 0, n, "typedef"), is_extern = has(s, 0, n, "extern");
    int depth = 0, seg = start;
    for (int i = start; i <= n; i++) {
        if (i < n) {
            const tok *t = &s->st[i];
            if (punct(t, '(') || punct(t, '[')) { depth++; continue; }
            if (punct(t, ')') || punct(t, ']')) { depth -= depth > 0; continue; }
            if (!punct(t, ',') || depth) continue;
        }
        if (i > seg) declarator(s, seg, i, seg == 0, is_typedef, is_extern);
        seg = i + 1;
    }
}

static void open_brace(scan *s) {                     /* { at file scope */
    int n = s->n, kind = B_SKIPC;
    if (s->paren) kind = B_SKIPC;
    else {
        int agg = -1, call = -1, eq = -1, depth = 0;
        for (int i = 0; i < n; i++) {
            const tok *t = &s->st[i];
            if (punct(t, '(')) { if (!depth && call < 0) call = i; depth++; }
            else if (punct(t, ')')) depth -= depth > 0;
            else if (!depth && punct(t, '=') && eq < 0) eq = i;
            else if (!depth && agg_kind(t)) agg = i;
        }
        if (agg >= 0 && (call < 0 || call < agg) && (eq < 0 || eq < agg)) {   /* struct s {, enum {, class c : base { */
            if (agg + 1 < n && name_tok(&s->st[agg + 1])) add(s->x, s->file, &s->st[agg + 1], agg_kind(&s->st[agg]), 1);
            kind = agg_kind(&s->st[agg]) == SYM_ENUM ? B_ENUM : B_AGG;
            s->enum_prev = 1;
            s->enum_paren = 0;
        } else if (has(s, 0, n, "namespace") || (n >= 2 && is(&s->st[0], "extern") && s->st[1].kind == T_STR)) {
            kind = B_NS;
            clear(s);
        } else if (call >= 0 && (eq < 0 || eq > call)) {    /* a function's body */
            const tok *name = NULL;
            if (call + 1 < n && punct(&s->st[call + 1], '*')) {
                for (int j = call + 1; j < n; j++) if (name_tok(&s->st[j])) { name = &s->st[j]; break; }
            } else if (call > 1 && name_tok(&s->st[call - 1])) name = &s->st[call - 1];   /* not NAME(...) { : a macro's use */
            if (name) add(s->x, s->file, name, SYM_FUNC, 1);
            kind = B_SKIP;
        }
    }
    if (s->depth < MAX_DEPTH) s->stack[s->depth++] = kind;
}

static void close_brace(scan *s) {
    if (!s->depth) return;
    int kind = s->stack[--s->depth];
    int top = s->depth ? s->stack[s->depth - 1] : B_NS;
    if (top != B_NS) return;
    if (kind == B_SKIP || kind == B_NS) clear(s);    /* a function ended, or a namespace */
    else if (kind == B_AGG || kind == B_ENUM) s->body_end = s->n;
}

int sx_set_text(symidx *x, const char *path, const char *text, size_t len) {
    int f = sx_file(x, path);
    if (f < 0) {
        if (x->nfiles == x->capfiles) {
            x->capfiles = x->capfiles ? x->capfiles * 2 : 64;
            x->files = realloc(x->files, sizeof *x->files * (size_t)x->capfiles);
        }
        f = x->nfiles++;
        memset(&x->files[f], 0, sizeof x->files[f]);
        x->files[f].path = xstrdup(path);
    } else {
        drop_syms(x, f);
        sv_free(&x->files[f].includes);
    }
    x->files[f].mtime = -1;
    x->files[f].seen = 1;
    scan *s = calloc(1, sizeof *s);
    s->x = x;
    s->file = f;
    lex_init(&s->L, text, len);
    clear(s);
    tok t;
    int skip_next = 0;
    while (lex(&s->L, &t)) {
        if (t.bol && punct(&t, '#')) { preprocessor(s); continue; }
        int top = s->depth ? s->stack[s->depth - 1] : B_NS;
        if (top == B_SKIP || top == B_SKIPC || top == B_AGG) {
            if (punct(&t, '{') && s->depth < MAX_DEPTH) s->stack[s->depth++] = B_SKIP;
            else if (punct(&t, '}')) close_brace(s);
            continue;
        }
        if (top == B_ENUM) {
            if (punct(&t, '{') && s->depth < MAX_DEPTH) s->stack[s->depth++] = B_SKIP;
            else if (punct(&t, '}')) close_brace(s);
            else if (punct(&t, '(')) s->enum_paren++;
            else if (punct(&t, ')')) s->enum_paren -= s->enum_paren > 0;
            else if (punct(&t, ',') && !s->enum_paren) { s->enum_prev = 1; continue; }
            else if (s->enum_prev && name_tok(&t)) add(x, f, &t, SYM_CONST, 1);
            s->enum_prev = 0;
            continue;
        }
        if (skip_next) {                               /* __attribute__((...)) and the like */
            skip_next = 0;
            if (punct(&t, '(')) {
                int d = 1;
                while (d && lex(&s->L, &t)) d += punct(&t, '(') - punct(&t, ')');
                continue;
            }
        }
        if (t.kind == T_ID && skip_group(&t)) { skip_next = 1; continue; }
        if (punct(&t, '{')) { open_brace(s); continue; }
        if (punct(&t, '}')) { close_brace(s); clear(s); continue; }
        if (punct(&t, ';') && !s->paren) { statement(s); clear(s); continue; }
        if (punct(&t, '(')) s->paren++;
        else if (punct(&t, ')')) s->paren -= s->paren > 0;
        if (s->n < MAX_TOKS) s->st[s->n++] = t;
    }
    free(s);
    return f;
}

int sx_refresh_file(symidx *x, const char *path, const char *real) {
    int64_t m = mtime_ns(real);
    int f = sx_file(x, path);
    if (m < 0) { sx_drop(x, path); return -1; }
    if (f >= 0 && x->files[f].mtime == m) { x->files[f].seen = 1; return 0; }
    size_t n;
    char *text = read_file(real, &n);
    if (!text) { sx_drop(x, path); return -1; }
    f = sx_set_text(x, path, text, n);
    x->files[f].mtime = m;
    free(text);
    return 1;
}

void sx_unsee(symidx *x) { for (int i = 0; i < x->nfiles; i++) x->files[i].seen = 0; }

void sx_sweep(symidx *x) {
    for (int i = x->nfiles - 1; i >= 0; i--)
        if (!x->files[i].seen) { char *p = xstrdup(x->files[i].path); sx_drop(x, p); free(p); }
}

int sx_lookup(const symidx *x, const char *name, int *out, int max) {
    int n = 0;
    for (int f = 0; f < x->nfiles; f++)                /* by file, then by place in it */
        for (int i = 0; i < x->nsyms; i++)
            if (x->syms[i].file == f && !strcmp(x->syms[i].name, name)) { if (n < max) out[n] = i; n++; }
    return n;
}

const char *sx_kind_name(int kind) {
    static const char *const names[] = { "?", "function", "variable", "typedef", "struct", "union", "enum",
                                         "enumerator", "macro", "class" };
    return kind > 0 && kind <= SYM_CLASS ? names[kind] : names[0];
}

int sx_refs(const char *text, size_t n, const char *name, sx_ref_fn fn, void *ctx) {
    lexer L;
    tok t;
    int len = (int)strlen(name), count = 0;
    lex_init(&L, text, n);
    while (lex(&L, &t))
        if (t.kind == T_ID && t.n == len && !memcmp(t.s, name, (size_t)len)) { if (fn) fn(ctx, t.line, t.col); count++; }
    return count;
}

char *sx_include_on(const char *line, size_t n) {
    symidx x;
    sx_init(&x);
    sx_set_text(&x, "", line, n);
    char *inc = x.files[0].includes.n ? xstrdup(x.files[0].includes.v[0]) : NULL;
    sx_free(&x);
    return inc;
}

/* ---- a project's ---------------------------------------------------------------------------- */

int sx_c_file(const char *rel) {
    return (is_source_file(rel) && !ends_with(rel, ".S") && !ends_with(rel, ".s")) || is_header_file(rel);
}

static void tree_files(const fnode *n, strv *out) {
    for (int i = 0; i < n->nkids; i++) {
        const fnode *k = n->kids[i];
        if (k->is_dir) tree_files(k, out);
        else if (sx_c_file(k->rel) && !sv_has(out, k->rel)) sv_push(out, k->rel);
    }
}

void sx_project_files(const project *p, const fnode *tree, strv *out) {
    if (tree) tree_files(tree, out);
    for (int i = 0; i < p->incdirs.n; i++) {
        const char *dir = p->incdirs.v[i];
        char *abs = dir[0] == '/' ? xstrdup(dir) : xprintf("%s/%s", p->root, dir);
        DIR *d = opendir(abs);
        struct dirent *e;
        strv names = { 0 };
        while (d && (e = readdir(d))) if (e->d_name[0] != '.' && is_header_file(e->d_name)) sv_push(&names, e->d_name);
        if (d) closedir(d);
        sv_sort(&names);
        for (int k = 0; k < names.n; k++) {
            char *rel = !strcmp(dir, ".") ? xstrdup(names.v[k]) : xprintf("%s/%s", dir, names.v[k]);
            if (!sv_has(out, rel)) sv_push(out, rel);
            free(rel);
        }
        sv_free(&names);
        free(abs);
    }
}

void sx_refresh_project(symidx *x, const project *p, const fnode *tree) {
    strv files = { 0 };
    sx_project_files(p, tree, &files);
    sx_unsee(x);
    for (int i = 0; i < files.n; i++) {
        const char *rel = files.v[i];
        char *real = rel[0] == '/' ? xstrdup(rel) : xprintf("%s/%s", p->root, rel);
        sx_refresh_file(x, rel, real);
        free(real);
    }
    sx_sweep(x);
    sv_free(&files);
}
