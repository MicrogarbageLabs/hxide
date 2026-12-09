/* fileops.h -- making files and folders, and moving things to the trash.
 *
 * The trash is the desktop's (the freedesktop.org Trash spec, as file
 * managers use): $XDG_DATA_HOME/Trash, else ~/.local/share/Trash, with a
 * .trashinfo file saying where each thing came from and when, so the file
 * manager can put it back. Something on another drive goes to that drive's
 * own .Trash-UID at its top. A folder goes whole, everything in it with it.
 * Nothing is ever deleted outright: if it can't be moved to a trash, it stays.
 */
#ifndef HXIDE_FILEOPS_H
#define HXIDE_FILEOPS_H

#include <stddef.h>

int  fs_make_file(const char *path, char *err, size_t nerr);   /* 0 ok; an empty file; not if it's there */
int  fs_make_dir(const char *path, char *err, size_t nerr);    /* 0 ok; with any folders above it */
/* 0 ok; `where` (may be NULL) gets the trashed copy's path; free it */
int  fs_trash(const char *path, char **where, char *err, size_t nerr);
char *fs_trash_dir(void);                                      /* the home trash; free it */

/* Copy a file or a whole folder (links stay links, modes are kept) to dst,
   which must not be there. 0 ok. */
int  fs_copy(const char *src, const char *dst, char *err, size_t nerr);
/* Move (or rename) src to dst, which must not be there; across drives it's a
   copy, then the original is removed once the copy is whole. Not into itself. */
int  fs_move(const char *src, const char *dst, char *err, size_t nerr);
/* A path in dir for name that isn't taken: name, else "name copy", "name copy 2",
   ... with the extension kept at the end ("main copy.c"). Free it. */
char *fs_free_name(const char *dir, const char *name);

#endif
