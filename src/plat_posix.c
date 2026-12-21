/* plat_posix.c -- plat.h on Linux (and other POSIX systems). */
#ifndef _WIN32
#define _GNU_SOURCE
#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

static void child_fd(int want, int to, int flags) {
    if (want == PX_INHERIT) return;
    int fd = want == PX_NULL ? open("/dev/null", flags) : want;
    if (fd >= 0 && fd != to) dup2(fd, to);
}

int px_spawn(px_proc *p, const char *const *argv, const px_opts *o) {
    static const px_opts none = PX_OPTS;
    if (!o) o = &none;
    int report[2];                                   /* exec's failure, back to us */
    if (pipe2(report, O_CLOEXEC)) return -1;
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) { int e = errno; close(report[0]); close(report[1]); errno = e; return -1; }
    if (pid == 0) {
        close(report[0]);
        if (o->group) setpgid(0, 0);
        int out = o->out, err = o->err;
        if (err == 1 && out != PX_INHERIT) err = out;   /* "stderr to stdout" means the new stdout */
        child_fd(o->in, 0, O_RDONLY);
        child_fd(out, 1, O_WRONLY);
        child_fd(err, 2, O_WRONLY);
        for (int i = 0; o->env && o->env[i]; i++) {
            const char *kv = o->env[i], *eq = strchr(kv, '=');
            if (!eq) { unsetenv(kv); continue; }
            char *name = strndup(kv, (size_t)(eq - kv));
            setenv(name, eq + 1, 1);
            free(name);
        }
        if (o->dir && chdir(o->dir)) { int e = errno; if (write(report[1], &e, sizeof e) < 0) { } _exit(127); }
        execvp(argv[0], (char *const *)argv);
        int e = errno;
        if (write(report[1], &e, sizeof e) < 0) { }
        _exit(127);
    }
    close(report[1]);
    if (o->group) setpgid(pid, pid);
    int e = 0;
    ssize_t n;
    while ((n = read(report[0], &e, sizeof e)) < 0 && errno == EINTR) { }
    close(report[0]);
    if (n == (ssize_t)sizeof e) {                    /* it never ran */
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) { }
        errno = e;
        return -1;
    }
    p->id = pid;
    p->job = o->group;
    return 0;
}

int px_wait(px_proc *p, int *status) {
    int st = 0;
    pid_t r;
    while ((r = waitpid((pid_t)p->id, &st, 0)) < 0 && errno == EINTR) { }
    if (status) *status = st;
    return r < 0 ? -1 : 0;
}

int px_try_wait(px_proc *p, int *status) {
    int st = 0;
    pid_t r = waitpid((pid_t)p->id, &st, WNOHANG);
    if (r == 0) return 0;
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (status) *status = st;
    return 1;
}

int px_wait_any(px_proc *ps, int n, int *status) {
    for (;;) {
        int st = 0;
        pid_t r = wait(&st);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        for (int i = 0; i < n; i++)
            if (ps[i].id == r) { if (status) *status = st; return i; }
    }
}

void px_kill(px_proc *p) {
    if (p->id <= 0) return;
    if (p->job) kill(-(pid_t)p->id, SIGKILL);
    kill((pid_t)p->id, SIGKILL);
}

void px_term(px_proc *p) {
    if (p->id <= 0) return;
    kill(p->job ? -(pid_t)p->id : (pid_t)p->id, SIGTERM);
}

int px_pipe(int fd[2]) {
    static int once;
    if (!once) { signal(SIGPIPE, SIG_IGN); once = 1; }   /* a reader that went away is an error, not a death */
    return pipe2(fd, O_CLOEXEC);
}

const char *px_self(void) {
    static char exe[PATH_MAX];
    if (!*exe) {
        ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        if (n <= 0) return NULL;
        exe[n] = 0;
    }
    return exe;
}

void px_quiet_console(void) { }

int px_ncpu(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }

char *px_realpath(const char *path, char *resolved) { return realpath(path, resolved); }
int px_is_abs(const char *path) { return path[0] == '/'; }
const char *px_home(void) { const char *h = getenv("HOME"); return h && *h ? h : "/tmp"; }

int64_t px_mtime_ns(const char *path) {
    struct stat st;
    if (stat(path, &st)) return -1;
    return (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
}

int px_exe_exists(const char *path) { return access(path, X_OK) == 0; }
char px_path_list_sep(void) { return ':'; }

int px_lock(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB)) {
        int held = errno == EWOULDBLOCK;
        close(fd);
        return held ? -2 : -1;
    }
    return fd;
}

const char *px_signame(int sig) { return strsignal(sig); }

char *px_tmpdir(const char *prefix) {
    const char *t = getenv("TMPDIR");
    size_t n = strlen(t && *t ? t : "/tmp") + strlen(prefix) + 10;
    char *d = malloc(n);
    if (!d) return NULL;
    snprintf(d, n, "%s/%s-XXXXXX", t && *t ? t : "/tmp", prefix);
    if (!mkdtemp(d)) { free(d); return NULL; }
    return d;
}
#endif
