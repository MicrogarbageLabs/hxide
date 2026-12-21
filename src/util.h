/* util.h -- strings, lists, files and processes, shared by the rest of hxide. */
#ifndef HXIDE_UTIL_H
#define HXIDE_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include "plat.h"

#if defined(__MINGW32__) && !defined(__clang__)
#define HX_PRINTF gnu_printf                    /* MinGW's C99 printf, not Microsoft's */
#else
#define HX_PRINTF printf
#endif

/* a growable list of owned strings */
typedef struct { char **v; int n, cap; } strv;
void sv_push(strv *s, const char *str);          /* copies */
void sv_push_own(strv *s, char *str);            /* takes */
void sv_append(strv *s, const strv *from);
void sv_free(strv *s);
int  sv_has(const strv *s, const char *str);
void sv_sort(strv *s);

/* a growable byte buffer, always NUL-terminated */
typedef struct { char *s; size_t n, cap; } buf;
void buf_add(buf *b, const char *data, size_t n);
void buf_adds(buf *b, const char *str);
void buf_addf(buf *b, const char *fmt, ...) __attribute__((format(HX_PRINTF, 2, 3)));
void buf_free(buf *b);

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xprintf(const char *fmt, ...) __attribute__((format(HX_PRINTF, 1, 2)));
int   starts_with(const char *s, const char *prefix);
int   ends_with(const char *s, const char *suffix);

/* Split on whitespace; "double" and 'single' quotes group, backslash escapes. */
void split_words(const char *s, strv *out);

/* files */
char   *read_file(const char *path, size_t *n);  /* NUL-terminated; NULL if it can't */
int     write_file(const char *path, const char *data, size_t n);   /* 0 ok; makes the directories */
int     mkdirs(const char *dir);                 /* mkdir -p; 0 ok */
int     mkdirs_for(const char *file);            /* the file's directory */
int64_t mtime_ns(const char *path);              /* -1 if it isn't there */
int     is_dir(const char *path);
int     remove_tree(const char *path);           /* rm -rf, not following links; 0 ok */
struct stat;
/* each file under dir (not folders; links not followed), path as dir/sub/name; 0, or what fn said */
int     walk_files(const char *dir, int (*fn)(const char *path, const struct stat *st, void *ctx), void *ctx);
int     find_in_path(const char *prog);          /* 1 if $PATH has it (or it's a path that runs) */
int     stderr_is_tty(void);

#endif
