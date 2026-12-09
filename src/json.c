/* json.c -- see json.h. */
#include "json.h"

#include <stdlib.h>
#include <string.h>

typedef struct { const char *p, *end; int depth; } rd;

static void ws(rd *r) { while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r')) r->p++; }

static json *node(int type) {
    json *j = xmalloc(sizeof *j);
    memset(j, 0, sizeof *j);
    j->type = type;
    return j;
}

static void add_kid(json *j, char *key, json *kid) {
    j->kids = xrealloc(j->kids, sizeof *j->kids * (size_t)(j->n + 1));
    if (j->type == J_OBJ) j->keys = xrealloc(j->keys, sizeof *j->keys * (size_t)(j->n + 1)), j->keys[j->n] = key;
    j->kids[j->n++] = kid;
}

static void put_utf8(buf *b, unsigned cp) {
    char u[4];
    if (cp < 0x80) { u[0] = (char)cp; buf_add(b, u, 1); }
    else if (cp < 0x800) { u[0] = (char)(0xC0 | cp >> 6); u[1] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 2); }
    else if (cp < 0x10000) { u[0] = (char)(0xE0 | cp >> 12); u[1] = (char)(0x80 | (cp >> 6 & 0x3F)); u[2] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 3); }
    else { u[0] = (char)(0xF0 | cp >> 18); u[1] = (char)(0x80 | (cp >> 12 & 0x3F)); u[2] = (char)(0x80 | (cp >> 6 & 0x3F)); u[3] = (char)(0x80 | (cp & 0x3F)); buf_add(b, u, 4); }
}

static int hex4(const char *p, unsigned *v) {
    *v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10) : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 99;
        if (d > 15) return -1;
        *v = *v * 16 + d;
    }
    return 0;
}

static char *read_str(rd *r) {
    if (r->p >= r->end || *r->p != '"') return NULL;
    r->p++;
    buf b = { 0 };
    buf_add(&b, "", 0);
    while (r->p < r->end && *r->p != '"') {
        char c = *r->p++;
        if (c != '\\') { buf_add(&b, &c, 1); continue; }
        if (r->p >= r->end) break;
        char e = *r->p++;
        switch (e) {
        case 'n': buf_add(&b, "\n", 1); break;
        case 't': buf_add(&b, "\t", 1); break;
        case 'r': buf_add(&b, "\r", 1); break;
        case 'b': buf_add(&b, "\b", 1); break;
        case 'f': buf_add(&b, "\f", 1); break;
        case 'u': {
            unsigned cp;
            if (r->end - r->p < 4 || hex4(r->p, &cp)) { buf_free(&b); return NULL; }
            r->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' && r->p[1] == 'u') {   /* a surrogate pair */
                unsigned lo;
                if (!hex4(r->p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); r->p += 6; }
            }
            put_utf8(&b, cp);
            break;
        }
        default: buf_add(&b, &e, 1);
        }
    }
    if (r->p >= r->end) { buf_free(&b); return NULL; }
    r->p++;
    return b.s;
}

static json *value(rd *r) {
    ws(r);
    if (r->p >= r->end || ++r->depth > 200) return NULL;
    json *j = NULL;
    char c = *r->p;
    if (c == '{' || c == '[') {
        int obj = c == '{';
        j = node(obj ? J_OBJ : J_ARR);
        r->p++;
        ws(r);
        if (r->p < r->end && *r->p == (obj ? '}' : ']')) { r->p++; r->depth--; return j; }
        for (;;) {
            char *key = NULL;
            if (obj) {
                ws(r);
                if (!(key = read_str(r))) { json_free(j); return NULL; }
                ws(r);
                if (r->p >= r->end || *r->p != ':') { free(key); json_free(j); return NULL; }
                r->p++;
            }
            json *v = value(r);
            if (!v) { free(key); json_free(j); return NULL; }
            add_kid(j, key, v);
            ws(r);
            if (r->p < r->end && *r->p == ',') { r->p++; continue; }
            if (r->p < r->end && *r->p == (obj ? '}' : ']')) { r->p++; break; }
            json_free(j);
            return NULL;
        }
    } else if (c == '"') {
        char *s = read_str(r);
        if (!s) return NULL;
        j = node(J_STR);
        j->str = s;
    } else if (c == 't' && r->end - r->p >= 4 && !memcmp(r->p, "true", 4)) { j = node(J_BOOL); j->num = 1; r->p += 4; }
    else if (c == 'f' && r->end - r->p >= 5 && !memcmp(r->p, "false", 5)) { j = node(J_BOOL); r->p += 5; }
    else if (c == 'n' && r->end - r->p >= 4 && !memcmp(r->p, "null", 4)) { j = node(J_NULL); r->p += 4; }
    else if (c == '-' || (c >= '0' && c <= '9')) {
        char tmp[64];
        size_t k = 0;
        while (r->p < r->end && k < sizeof tmp - 1 && strchr("+-0123456789.eE", *r->p)) tmp[k++] = *r->p++;
        tmp[k] = 0;
        char *e;
        double v = strtod(tmp, &e);
        if (e == tmp) return NULL;
        j = node(J_NUM);
        j->num = v;
    }
    r->depth--;
    return j;
}

json *json_parse(const char *s, size_t n) {
    rd r = { s, s + n, 0 };
    json *j = value(&r);
    ws(&r);
    if (j && r.p != r.end) { json_free(j); return NULL; }
    return j;
}

void json_free(json *j) {
    if (!j) return;
    for (int i = 0; i < j->n; i++) { json_free(j->kids[i]); if (j->keys) free(j->keys[i]); }
    free(j->kids); free(j->keys); free(j->str); free(j);
}

const json *json_get(const json *o, const char *key) {
    if (!o || o->type != J_OBJ) return NULL;
    for (int i = 0; i < o->n; i++) if (!strcmp(o->keys[i], key)) return o->kids[i];
    return NULL;
}

const json *json_at(const json *a, int i) {
    if (!a || a->type != J_ARR || i < 0 || i >= a->n) return NULL;
    return a->kids[i];
}

const json *json_path(const json *j, const char *path) {
    char key[128];
    while (j && *path) {
        size_t k = 0;
        while (*path && *path != '.' && k < sizeof key - 1) key[k++] = *path++;
        key[k] = 0;
        if (*path == '.') path++;
        if (j->type == J_ARR) {
            char *e;
            long i = strtol(key, &e, 10);
            j = *e ? NULL : json_at(j, (int)i);
        } else j = json_get(j, key);
    }
    return j;
}

const char *json_str(const json *j, const char *dflt) { return j && j->type == J_STR ? j->str : dflt; }
double json_num(const json *j, double dflt) { return j && (j->type == J_NUM || j->type == J_BOOL) ? j->num : dflt; }
int json_len(const json *j) { return j && (j->type == J_ARR || j->type == J_OBJ) ? j->n : 0; }

void json_put_strn(buf *b, const char *s, size_t n) {
    buf_add(b, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') buf_adds(b, "\\\"");
        else if (c == '\\') buf_adds(b, "\\\\");
        else if (c == '\n') buf_adds(b, "\\n");
        else if (c == '\r') buf_adds(b, "\\r");
        else if (c == '\t') buf_adds(b, "\\t");
        else if (c < 0x20) buf_addf(b, "\\u%04x", c);
        else buf_add(b, (const char *)&c, 1);
    }
    buf_add(b, "\"", 1);
}

void json_put_str(buf *b, const char *s) { json_put_strn(b, s, strlen(s)); }
