/* plat.h -- what differs between Linux and Windows: running programs, and a few things about
 * files and paths. plat_posix.c and plat_win.c each provide it; the rest of hxide is the same
 * on both.
 *
 * Paths inside hxide use '/' on Windows too (Windows takes either), and px_realpath and
 * px_self give them that way. Wait statuses are waitpid's on both: on Windows a program's
 * exit code is WEXITSTATUS, and a crash (an access violation, abort's fast fail) is the
 * signal POSIX would have sent, so the code that reads them doesn't change.
 *
 * Include this after the system headers: on Windows it fills in what MinGW lacks (setenv,
 * getline, two-argument mkdir, rename over a file that's there, waitpid's macros). */
#ifndef HXIDE_PLAT_H
#define HXIDE_PLAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

/* ---- programs --------------------------------------------------------------------------- */

typedef struct { intptr_t id, job; } px_proc;   /* POSIX: the pid; Windows: process and job handles */

enum { PX_INHERIT = -1, PX_NULL = -2 };     /* for px_opts' in, out and err */

typedef struct {
    int in, out, err;            /* the child's: an fd of ours, PX_INHERIT, or PX_NULL */
    const char *dir;             /* its working folder, or NULL for ours */
    const char *const *env;      /* NAME=VALUE to set (NAME alone: unset), NULL-ended, or NULL */
    int group;                   /* its own process group (Windows: job), so px_kill ends
                                    everything it starts too */
} px_opts;
#define PX_OPTS { PX_INHERIT, PX_INHERIT, PX_INHERIT, NULL, NULL, 0 }

/* Start argv[0] (looked for in PATH when it has no '/'; on Windows ".exe" is added).
   0, or -1 with errno (ENOENT: no such program). */
int  px_spawn(px_proc *p, const char *const *argv, const px_opts *o);
int  px_wait(px_proc *p, int *status);           /* until it ends: 0, or -1 */
int  px_try_wait(px_proc *p, int *status);       /* 1 it ended, 0 it's running, -1 error */
int  px_wait_any(px_proc *ps, int n, int *status);  /* the index of one that ended (ps[i].id 0: skipped), or -1 */
void px_kill(px_proc *p);                        /* at once, and its group */
void px_term(px_proc *p);                        /* asked to stop (SIGTERM to its group); Windows: px_kill */

int  px_pipe(int fd[2]);                    /* fd[0] reads what fd[1] writes; children don't get them */
const char *px_self(void);                  /* this program's path */
int  px_ncpu(void);
void px_quiet_console(void);                 /* Windows: close the console Explorer opened just for us */

/* ---- files and paths --------------------------------------------------------------------- */

char       *px_realpath(const char *path, char *resolved);   /* realpath's contract; '/' on Windows */
int         px_is_abs(const char *path);                       /* "/x", "C:/x", "C:\x", "\\server" */
const char *px_home(void);                                     /* HOME, or USERPROFILE */
int64_t     px_mtime_ns(const char *path);                     /* -1 if it isn't there */
int         px_exe_exists(const char *path);                   /* a program there (Windows: path.exe too) */
char        px_path_list_sep(void);                            /* PATH's ':' or ';' */
/* Hold path's lock while the fd is open: the fd, -2 if another process holds it, -1 error. */
int         px_lock(const char *path);
const char *px_signame(int sig);                               /* "Segmentation fault", ... */
char       *px_tmpdir(const char *prefix);                     /* a new empty folder in the system's temp: malloc'd, or NULL */

#ifdef _WIN32
/* ---- what MinGW lacks ----------------------------------------------------------------------- */
#include <direct.h>
#include <io.h>
#include <stdlib.h>

#define WIFEXITED(s)   (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0)
#define WTERMSIG(s)    ((s) & 0x7f)
#ifndef SIGKILL
#define SIGKILL 9
#endif
#undef  X_OK
#define X_OK 0                                   /* Windows has no execute bit: "it's there" */
#define lstat stat
#define S_ISLNK(m) 0
#define mkdir(path, mode) _mkdir(path)
#define realpath(p, r) px_realpath(p, r)
#define strsignal(s) px_signame(s)

int     setenv(const char *name, const char *value, int overwrite);
int     unsetenv(const char *name);
char   *strndup(const char *s, size_t n);
void   *memmem(const void *hay, size_t n, const void *needle, size_t k);
ssize_t getline(char **line, size_t *cap, FILE *f);
int     px_rename(const char *from, const char *to);   /* replacing what's there, as POSIX's does */
#define rename(a, b) px_rename(a, b)
/* Into the Recycle Bin: 0, or -1 with a message in err */
int     px_recycle(const char *path, char *err, size_t nerr);
#else
#define O_BINARY 0
#endif

#endif
