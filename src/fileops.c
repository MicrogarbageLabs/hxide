/* fileops.c -- see fileops.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "fileops.h"
#include "util.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "plat.h"

int fs_make_file(const char *path, char *err, size_t nerr) {
    if (mkdirs_for(path)) { snprintf(err, nerr, "can't make the folder for %s: %s", path, strerror(errno)); return -1; }
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) { snprintf(err, nerr, "%s: %s", path, errno == EEXIST ? "it's already there" : strerror(errno)); return -1; }
    close(fd);
    return 0;
}

int fs_make_dir(const char *path, char *err, size_t nerr) {
    struct stat st;
    if (!lstat(path, &st)) { snprintf(err, nerr, "%s: it's already there", path); return -1; }
    if (mkdirs(path)) { snprintf(err, nerr, "%s: %s", path, strerror(errno)); return -1; }
    return 0;
}

char *fs_trash_dir(void) {
    const char *x = getenv("XDG_DATA_HOME");
    if (x && px_is_abs(x)) return xprintf("%s/Trash", x);
    return xprintf("%s/.local/share/Trash", px_home());
}

/* the path, absolute, without following a last symlink (the link is what goes) */
static char *absolute(const char *path) {
    char *copy = xstrdup(path);
    size_t n = strlen(copy);
    while (n > 1 && copy[n - 1] == '/') copy[--n] = 0;
    char *slash = strrchr(copy, '/');
    char *dir = slash ? (slash == copy ? xstrdup("/") : xprintf("%.*s", (int)(slash - copy), copy)) : xstrdup(".");
    const char *base = slash ? slash + 1 : copy;
    char *real = realpath(dir, NULL);
    char *out = real ? xprintf("%s/%s", strcmp(real, "/") ? real : "", base) : NULL;   /* "/" + base, not "//" */
    free(real); free(dir); free(copy);
    return out;
}

#ifndef _WIN32
static void url_path(buf *b, const char *p) {           /* Path= in a .trashinfo is URL-escaped */
    for (const unsigned char *c = (const unsigned char *)p; *c; c++) {
        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-_.~", *c)) buf_add(b, (const char *)c, 1);
        else buf_addf(b, "%%%02X", *c);
    }
}

/* Into one trash: reserve a name with its info file (made exclusively, as the
   spec says), then move. 0 ok, else errno (EXDEV: another drive). */
static int trash_into(const char *trash, const char *abs, const char *info_path, char **where) {
    char *files = xprintf("%s/files", trash), *info = xprintf("%s/info", trash);
    int rc = 0;
    if (mkdirs(files) || mkdirs(info)) { rc = errno ? errno : EIO; goto out; }
    chmod(trash, 0700);
    const char *base = strrchr(abs, '/') + 1;
    char now[32];
    time_t t = time(NULL);
    strftime(now, sizeof now, "%Y-%m-%dT%H:%M:%S", localtime(&t));
    for (int k = 1; k < 10000; k++) {
        char *name = k == 1 ? xstrdup(base) : xprintf("%s.%d", base, k);
        char *ipath = xprintf("%s/%s.trashinfo", info, name);
        int fd = open(ipath, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            int e = errno;
            free(ipath); free(name);
            if (e == EEXIST) continue;
            rc = e;
            goto out;
        }
        buf b = { 0 };
        buf_adds(&b, "[Trash Info]\nPath=");
        url_path(&b, info_path);
        buf_addf(&b, "\nDeletionDate=%s\n", now);
        ssize_t w = write(fd, b.s, b.n);
        close(fd);
        buf_free(&b);
        char *dest = xprintf("%s/%s", files, name);
        struct stat st;
        if (w < 0 || !lstat(dest, &st)) { unlink(ipath); free(dest); free(ipath); free(name); if (w < 0) { rc = EIO; goto out; } continue; }
        if (rename(abs, dest)) {
            rc = errno;
            unlink(ipath);
            free(dest);
        } else if (where) *where = dest;
        else free(dest);
        free(ipath); free(name);
        goto out;
    }
    rc = EEXIST;
out:
    free(files); free(info);
    return rc;
}

/* the top of the drive a path is on: the last folder up with the same device */
static char *drive_top(const char *abs) {
    char *p = xstrdup(abs);
    struct stat st;
    if (lstat(p, &st)) { free(p); return NULL; }
    dev_t dev = st.st_dev;
    for (;;) {
        char *slash = strrchr(p, '/');
        if (!slash) break;
        char *up = slash == p ? xstrdup("/") : xprintf("%.*s", (int)(slash - p), p);
        struct stat su;
        if (lstat(up, &su) || su.st_dev != dev) { free(up); break; }
        free(p);
        p = up;
        if (!strcmp(p, "/")) break;
    }
    return p;
}

#endif

int fs_trash(const char *path, char **where, char *err, size_t nerr) {
    if (where) *where = NULL;
#ifdef _WIN32
    return px_recycle(path, err, nerr);               /* Windows' own Recycle Bin */
#else
    char *abs = absolute(path);
    struct stat st;
    if (!abs || lstat(abs, &st)) { snprintf(err, nerr, "%s: it isn't there", path); free(abs); return -1; }
    if (!strcmp(abs, "/") || !strrchr(abs, '/')[1]) { snprintf(err, nerr, "won't trash %s", abs); free(abs); return -1; }
    char *home = fs_trash_dir();
    if (!strncmp(abs, home, strlen(home)) && (abs[strlen(home)] == '/' || !abs[strlen(home)])) {
        snprintf(err, nerr, "%s is in the trash already", path);
        free(home); free(abs);
        return -1;
    }
    int rc = trash_into(home, abs, abs, where);
    if (rc == EXDEV) {                                  /* another drive: its own trash, at its top */
        char *top = drive_top(abs);
        if (top) {
            char *trash = xprintf("%s/.Trash-%d", strcmp(top, "/") ? top : "", (int)getuid());
            const char *rel = abs + (strcmp(top, "/") ? strlen(top) + 1 : 1);   /* relative to the top, as the spec says */
            rc = trash_into(trash, abs, rel, where);
            free(trash);
            free(top);
        }
    }
    if (rc) snprintf(err, nerr, "can't move %s to the trash: %s", path, strerror(rc));
    free(home);
    free(abs);
    return rc ? -1 : 0;
#endif
}

/* ---- copying and moving ---------------------------------------------------------- */

static int there(const char *p) { struct stat st; return !lstat(p, &st); }

static int copy_file(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY), out = -1, rc = -1;
    if (in < 0) return -1;
    out = open(dst, O_WRONLY | O_CREAT | O_EXCL, mode & 07777);
    if (out < 0) { close(in); return -1; }
    char b[65536];
    for (;;) {
        ssize_t n = read(in, b, sizeof b);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) goto done;
        if (n == 0) break;
        for (ssize_t off = 0; off < n;) {
            ssize_t w = write(out, b + off, (size_t)(n - off));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) goto done;
            off += w;
        }
    }
    rc = 0;
done:
    close(in);
    if (close(out)) rc = -1;
    return rc;
}

static int copy_any(const char *src, const char *dst) {
    struct stat st;
    if (lstat(src, &st)) return -1;
#ifndef _WIN32
    if (S_ISLNK(st.st_mode)) {
        char t[PATH_MAX];
        ssize_t n = readlink(src, t, sizeof t - 1);
        if (n < 0) return -1;
        t[n] = 0;
        return symlink(t, dst);
    }
#endif
    if (S_ISREG(st.st_mode)) return copy_file(src, dst, st.st_mode);
    if (!S_ISDIR(st.st_mode)) { errno = EINVAL; return -1; }
    if (mkdir(dst, (st.st_mode & 07777) | 0700)) return -1;
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    int rc = 0;
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *s = xprintf("%s/%s", src, e->d_name), *t = xprintf("%s/%s", dst, e->d_name);
        rc = copy_any(s, t);
        free(s); free(t);
    }
    closedir(d);
    if (!rc) chmod(dst, st.st_mode & 07777);
    return rc;
}

static int inside(const char *src, const char *dst) {   /* dst is src or in it */
    char *s = absolute(src), *d = absolute(dst);
    int r = s && d && !strncmp(d, s, strlen(s)) && (d[strlen(s)] == '/' || !d[strlen(s)]);
    free(s); free(d);
    return r;
}

int fs_copy(const char *src, const char *dst, char *err, size_t nerr) {
    if (!there(src)) { snprintf(err, nerr, "%s: it isn't there", src); return -1; }
    if (there(dst)) { snprintf(err, nerr, "%s: it's already there", dst); return -1; }
    if (inside(src, dst)) { snprintf(err, nerr, "can't copy %s into itself", src); return -1; }
    if (copy_any(src, dst)) {
        int e = errno;
        remove_tree(dst);                              /* not half a copy */
        snprintf(err, nerr, "can't copy %s: %s", src, strerror(e));
        return -1;
    }
    return 0;
}

int fs_move(const char *src, const char *dst, char *err, size_t nerr) {
    if (!there(src)) { snprintf(err, nerr, "%s: it isn't there", src); return -1; }
    if (there(dst)) { snprintf(err, nerr, "%s: it's already there", dst); return -1; }
    if (inside(src, dst)) { snprintf(err, nerr, "can't move %s into itself", src); return -1; }
    if (!rename(src, dst)) return 0;
    if (errno != EXDEV) { snprintf(err, nerr, "can't move %s: %s", src, strerror(errno)); return -1; }
    if (fs_copy(src, dst, err, nerr)) return -1;       /* another drive: copy, then the original goes */
    if (remove_tree(src)) { snprintf(err, nerr, "copied %s, but couldn't remove the original", src); return -1; }
    return 0;
}

char *fs_free_name(const char *dir, const char *name) {
    char *p = xprintf("%s/%s", dir, name);
    if (!there(p)) return p;
    free(p);
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) dot = name + strlen(name);   /* .bashrc: no extension */
    for (int k = 1;; k++) {
        p = k == 1 ? xprintf("%s/%.*s copy%s", dir, (int)(dot - name), name, dot)
                   : xprintf("%s/%.*s copy %d%s", dir, (int)(dot - name), name, k, dot);
        if (!there(p)) return p;
        free(p);
    }
}
