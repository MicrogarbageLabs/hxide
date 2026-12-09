/* hilite.h -- syntax colours, a line at a time. Small lexers for C, C++ and Rust for now;
 * tree-sitter can take its place behind the same calls. The state a line ends in
 * (inside a block comment, a continued #define) is where the next one starts, so
 * after an edit only the lines from there down are looked at again. */
#ifndef HXIDE_HILITE_H
#define HXIDE_HILITE_H

enum { HL_TEXT, HL_KEYWORD, HL_TYPE, HL_STRING, HL_NUMBER, HL_COMMENT, HL_PREPROC, HL_COUNT };
enum { LANG_NONE, LANG_C, LANG_RUST };

int hl_lang(const char *path);                      /* by extension */
/* Colours line s (n bytes) into kinds[n] (HL_*), starting in state `in`; returns the state it ends in. */
int hl_line(int lang, int in, const char *s, int n, unsigned char *kinds);

#endif
