/* fileops.c -- see fileops.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "fileops.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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
    if (x && x[0] == '/') return xprintf("%s/Trash", x);
    const char *home = getenv("HOME");
    return xprintf("%s/.local/share/Trash", home && *home ? home : "/tmp");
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
    char *out = real ? xprintf("%s/%s", strcmp(real, "/") ? real : "", base) : NULL;
    free(real); free(dir); free(copy);
    return out;
}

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

int fs_trash(const char *path, char **where, char *err, size_t nerr) {
    if (where) *where = NULL;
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
}
