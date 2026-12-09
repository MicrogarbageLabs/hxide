/* json.h -- enough JSON for the language server protocol: parse a message into a tree,
 * look things up by key or index, and write strings out escaped. */
#ifndef HXIDE_JSON_H
#define HXIDE_JSON_H

#include "util.h"

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct json {
    int           type;
    double        num;        /* J_NUM, and J_BOOL as 0/1 */
    char         *str;        /* J_STR (decoded UTF-8) */
    int           n;          /* J_ARR, J_OBJ: children */
    struct json **kids;
    char        **keys;       /* J_OBJ */
} json;

json       *json_parse(const char *s, size_t n);   /* NULL if it isn't JSON */
void        json_free(json *j);
const json *json_get(const json *obj, const char *key);    /* NULL if missing or not an object */
const json *json_at(const json *arr, int i);
const json *json_path(const json *j, const char *path);    /* "result.items.0.label" */
const char *json_str(const json *j, const char *dflt);     /* the string, or dflt */
double      json_num(const json *j, double dflt);
int         json_len(const json *j);                       /* array or object size; 0 otherwise */

void json_put_str(buf *b, const char *s);                  /* "s", escaped */
void json_put_strn(buf *b, const char *s, size_t n);

#endif
