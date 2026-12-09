/* hilite.c -- see hilite.h. */
#include "hilite.h"

#include <ctype.h>
#include <string.h>

enum { S_NORMAL = 0, S_BLOCK = 1, S_PREPROC = 2 };   /* S_PREPROC: a directive continued with \ */

static int ends(const char *p, const char *x) {
    size_t a = strlen(p), b = strlen(x);
    return a >= b && !strcmp(p + a - b, x);
}

int hl_lang(const char *path) {
    static const char *const c[] = { ".c", ".h", ".cc", ".cpp", ".cxx", ".c++", ".hh", ".hpp", ".hxx", ".inl", ".m", NULL };
    for (int i = 0; c[i]; i++) if (ends(path, c[i])) return LANG_C;
    if (ends(path, ".rs")) return LANG_RUST;
    return LANG_NONE;
}

static const char *const KEYWORDS[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern", "for", "goto",
    "if", "inline", "register", "restrict", "return", "sizeof", "static", "struct", "switch", "typedef",
    "union", "volatile", "while", "_Alignas", "_Alignof", "_Atomic", "_Generic", "_Noreturn", "_Static_assert",
    "_Thread_local", "alignas", "alignof", "static_assert", "thread_local", "true", "false", "NULL", "nullptr",
    "class", "namespace", "template", "typename", "public", "private", "protected", "virtual", "override",
    "final", "friend", "operator", "new", "delete", "this", "throw", "try", "catch", "noexcept", "using",
    "constexpr", "consteval", "constinit", "decltype", "explicit", "mutable", "concept", "requires",
    "co_await", "co_return", "co_yield", "static_cast", "dynamic_cast", "const_cast", "reinterpret_cast",
    "export", "import", "module", NULL };
static const char *const TYPES[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool", "_Bool",
    "_Complex", "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t", "wchar_t", "char8_t", "char16_t",
    "char32_t", "FILE", "va_list", NULL };

static int in_list(const char *const *list, const char *s, int n) {
    for (int i = 0; list[i]; i++) if ((int)strlen(list[i]) == n && !memcmp(list[i], s, (size_t)n)) return 1;
    return 0;
}

static int ident(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

/* ---- Rust ---------------------------------------------------------------------------- */

enum { R_STRING = 3 };                                /* a string that goes on past the line */

static const char *const RS_KEYWORDS[] = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern", "false",
    "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return",
    "self", "static", "struct", "super", "trait", "true", "type", "union", "unsafe", "use", "where", "while",
    "yield", "macro_rules", NULL };
static const char *const RS_TYPES[] = {
    "i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64",
    "bool", "char", "str", NULL };

/* from i, a string's end: past the closing quote (or n, still open) */
static int rs_string_end(const char *s, int n, int i, int *open) {
    while (i < n && s[i] != '"') { if (s[i] == '\\' && i + 1 < n) i++; i++; }
    *open = i >= n;
    return i < n ? i + 1 : n;
}

static int hl_rust(int in, const char *s, int n, unsigned char *k) {
    int i = 0;
    if (in == S_BLOCK) {
        int j = 0;
        while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) j++;
        if (j + 1 >= n) { memset(k, HL_COMMENT, (size_t)n); return S_BLOCK; }
        i = j + 2;
        memset(k, HL_COMMENT, (size_t)i);
    } else if (in == R_STRING) {
        int open;
        i = rs_string_end(s, n, 0, &open);
        memset(k, HL_STRING, (size_t)i);
        if (open) return R_STRING;
    }
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' && i + 1 < n && s[i + 1] == '/') { memset(k + i, HL_COMMENT, (size_t)(n - i)); return S_NORMAL; }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            int z = i + 2;
            while (z + 1 < n && !(s[z] == '*' && s[z + 1] == '/')) z++;
            if (z + 1 >= n) { memset(k + i, HL_COMMENT, (size_t)(n - i)); return S_BLOCK; }
            memset(k + i, HL_COMMENT, (size_t)(z + 2 - i));
            i = z + 2;
            continue;
        }
        if (c == '#' && i + 1 < n && (s[i + 1] == '[' || (s[i + 1] == '!' && i + 2 < n && s[i + 2] == '['))) {
            int z = i, depth = 0;                     /* #[derive(Debug)], #![allow(x)] */
            for (; z < n; z++) { if (s[z] == '[') depth++; else if (s[z] == ']' && --depth == 0) { z++; break; } }
            memset(k + i, HL_PREPROC, (size_t)(z - i));
            i = z;
            continue;
        }
        if (c == 'r' && i + 1 < n && (s[i + 1] == '"' || s[i + 1] == '#') && (i == 0 || !ident((unsigned char)s[i - 1]))) {
            int h = i + 1, hashes = 0;                /* r"...", r#"..."# */
            while (h < n && s[h] == '#') { h++; hashes++; }
            if (h < n && s[h] == '"') {
                int z = h + 1;
                for (; z < n; z++) {
                    if (s[z] != '"') continue;
                    int m = 0;
                    while (m < hashes && z + 1 + m < n && s[z + 1 + m] == '#') m++;
                    if (m == hashes) { z += 1 + m; break; }
                }
                if (z > n) z = n;
                memset(k + i, HL_STRING, (size_t)(z - i));
                i = z;
                continue;
            }
        }
        if (c == '"' || (c == 'b' && i + 1 < n && s[i + 1] == '"' && (i == 0 || !ident((unsigned char)s[i - 1])))) {
            int open, start = i;
            i = rs_string_end(s, n, i + (c == 'b' ? 2 : 1), &open);
            memset(k + start, HL_STRING, (size_t)(i - start));
            if (open) return R_STRING;
            continue;
        }
        if (c == '\'') {                              /* 'x', '\n', b'x' -- or a lifetime, 'a */
            int z = i + 1;
            if (z < n && s[z] == '\\') { z += 2; while (z < n && s[z] != '\'') z++; }
            else { z++; while (z < n && ((unsigned char)s[z] & 0xC0) == 0x80) z++; }   /* one character, UTF-8 too */
            if (z < n && s[z] == '\'') {
                memset(k + i, HL_STRING, (size_t)(z + 1 - i));
                i = z + 1;
            } else {
                z = i + 1;
                while (z < n && ident((unsigned char)s[z])) z++;
                memset(k + i, HL_TYPE, (size_t)(z - i));
                i = z;
            }
            continue;
        }
        if (isdigit(c)) {                             /* 1_000u32, 0xFF, 1.5e-3f64, but not 0..10's dots */
            int z = i;
            while (z < n && (isalnum((unsigned char)s[z]) || s[z] == '_' ||
                             (s[z] == '.' && z + 1 < n && isdigit((unsigned char)s[z + 1])) ||
                             ((s[z] == '+' || s[z] == '-') && (s[z - 1] == 'e' || s[z - 1] == 'E') && !(s[i] == '0' && i + 1 < n && s[i + 1] == 'x'))))
                z++;
            if (i == 0 || !ident((unsigned char)s[i - 1])) memset(k + i, HL_NUMBER, (size_t)(z - i));
            i = z;
            continue;
        }
        if (ident(c)) {
            int z = i;
            while (z < n && ident((unsigned char)s[z])) z++;
            int len = z - i;
            if (z < n && s[z] == '!' && !(z + 1 < n && s[z + 1] == '=')) memset(k + i, HL_PREPROC, (size_t)len + 1);   /* println! */
            else if (in_list(RS_KEYWORDS, s + i, len)) memset(k + i, HL_KEYWORD, (size_t)len);
            else if (in_list(RS_TYPES, s + i, len) || isupper(c)) memset(k + i, HL_TYPE, (size_t)len);   /* Self, String, Vec */
            i = z;
            continue;
        }
        i++;
    }
    return S_NORMAL;
}

int hl_line(int lang, int in, const char *s, int n, unsigned char *k) {
    memset(k, HL_TEXT, (size_t)n);
    if (lang == LANG_RUST) return hl_rust(in, s, n, k);
    if (lang != LANG_C) return S_NORMAL;
    int i = 0, state = in, preproc = in == S_PREPROC;
    if (state == S_BLOCK) {
        const char *e = NULL;
        for (int j = 0; j + 1 < n; j++) if (s[j] == '*' && s[j + 1] == '/') { e = s + j; break; }
        if (!e) { memset(k, HL_COMMENT, (size_t)n); return S_BLOCK; }
        i = (int)(e - s) + 2;
        memset(k, HL_COMMENT, (size_t)i);
        state = S_NORMAL;
    }
    int j = i;
    while (j < n && (s[j] == ' ' || s[j] == '\t')) j++;
    if (!preproc && j < n && s[j] == '#') {          /* #word, and <header> after #include */
        preproc = 1;
        int w = j + 1;
        while (w < n && (s[w] == ' ' || s[w] == '\t')) w++;
        while (w < n && ident((unsigned char)s[w])) w++;
        memset(k + j, HL_PREPROC, (size_t)(w - j));
        i = w;
        int incl = (w - j >= 8 && !memcmp(s + w - 7, "include", 7));
        while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
        if (incl && i < n && s[i] == '<') {
            int z = i;
            while (z < n && s[z] != '>') z++;
            if (z < n) z++;
            memset(k + i, HL_STRING, (size_t)(z - i));
            i = z;
        }
    }
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' && i + 1 < n && s[i + 1] == '/') { memset(k + i, HL_COMMENT, (size_t)(n - i)); return S_NORMAL; }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            int z = i + 2;
            while (z + 1 < n && !(s[z] == '*' && s[z + 1] == '/')) z++;
            if (z + 1 >= n) { memset(k + i, HL_COMMENT, (size_t)(n - i)); return S_BLOCK; }
            memset(k + i, HL_COMMENT, (size_t)(z + 2 - i));
            i = z + 2;
            continue;
        }
        if (c == '"' || c == '\'') {
            int z = i + 1;
            while (z < n && s[z] != (char)c) { if (s[z] == '\\' && z + 1 < n) z++; z++; }
            if (z < n) z++;
            memset(k + i, HL_STRING, (size_t)(z - i));
            i = z;
            continue;
        }
        if (isdigit(c) || (c == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))) {
            int z = i;                                 /* 0x1F, 1.5e-3f, 10'000, 42ull */
            while (z < n && (isalnum((unsigned char)s[z]) || s[z] == '.' || s[z] == '\'' ||
                             ((s[z] == '+' || s[z] == '-') && (s[z - 1] == 'e' || s[z - 1] == 'E' || s[z - 1] == 'p' || s[z - 1] == 'P'))))
                z++;
            if (i == 0 || !ident((unsigned char)s[i - 1])) memset(k + i, HL_NUMBER, (size_t)(z - i));
            i = z;
            continue;
        }
        if (ident(c)) {
            int z = i;
            while (z < n && ident((unsigned char)s[z])) z++;
            int len = z - i;
            if (in_list(KEYWORDS, s + i, len)) memset(k + i, HL_KEYWORD, (size_t)len);
            else if (in_list(TYPES, s + i, len) || (len > 2 && s[z - 2] == '_' && s[z - 1] == 't'))
                memset(k + i, HL_TYPE, (size_t)len);
            else if (preproc && len == 7 && !memcmp(s + i, "defined", 7)) memset(k + i, HL_PREPROC, 7);
            i = z;
            continue;
        }
        i++;
    }
    return preproc && n > 0 && s[n - 1] == '\\' ? S_PREPROC : S_NORMAL;
}
