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

int hl_line(int lang, int in, const char *s, int n, unsigned char *k) {
    memset(k, HL_TEXT, (size_t)n);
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
