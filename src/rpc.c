/* rpc.c -- see rpc.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "rpc.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct rpc {
    pid_t           pid;
    int             in, out;          /* the child's stdin (we write), stdout (we read) */
    pthread_t       reader;
    pthread_mutex_t mtx;
    strv            inbox;            /* messages read, oldest first (under mtx) */
    int             head;             /* the next one to take */
    int             gone;             /* the child's output ended (under mtx) */
    void          (*wake)(void *);
    void           *ctx;
};

static void *reader(void *arg) {
    rpc *r = arg;
    buf in = { 0 };
    char chunk[65536];
    for (;;) {
        ssize_t n = read(r->out, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        buf_add(&in, chunk, (size_t)n);
        int got = 0;
        for (;;) {                                    /* every whole message read so far */
            char *hdr_end = in.s ? strstr(in.s, "\r\n\r\n") : NULL;
            if (!hdr_end) break;
            const char *cl = strstr(in.s, "Content-Length:");
            if (!cl || cl > hdr_end) {                /* not a header we know: drop it */
                size_t skip = (size_t)(hdr_end + 4 - in.s);
                memmove(in.s, in.s + skip, in.n - skip + 1);
                in.n -= skip;
                continue;
            }
            size_t len = (size_t)strtoul(cl + 15, NULL, 10);
            size_t start = (size_t)(hdr_end + 4 - in.s);
            if (in.n < start + len) break;
            char *msg = xmalloc(len + 1);
            memcpy(msg, in.s + start, len);
            msg[len] = 0;
            memmove(in.s, in.s + start + len, in.n - start - len + 1);
            in.n -= start + len;
            pthread_mutex_lock(&r->mtx);
            sv_push_own(&r->inbox, msg);
            pthread_mutex_unlock(&r->mtx);
            got = 1;
        }
        if (got && r->wake) r->wake(r->ctx);
    }
    buf_free(&in);
    pthread_mutex_lock(&r->mtx);
    r->gone = 1;
    pthread_mutex_unlock(&r->mtx);
    if (r->wake) r->wake(r->ctx);
    return NULL;
}

rpc *rpc_start(char *const argv[], const char *log, void (*wake)(void *), void *ctx) {
    int to[2], from[2];
    if (pipe(to)) return NULL;
    if (pipe(from)) { close(to[0]); close(to[1]); return NULL; }
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) { close(to[0]); close(to[1]); close(from[0]); close(from[1]); return NULL; }
    if (pid == 0) {
        dup2(to[0], 0); dup2(from[1], 1);
        int err = log ? open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644) : open("/dev/null", O_WRONLY);
        if (err >= 0) { dup2(err, 2); close(err); }
        close(to[0]); close(to[1]); close(from[0]); close(from[1]);
        setpgid(0, 0);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(to[0]); close(from[1]);
    fcntl(to[1], F_SETFD, FD_CLOEXEC);
    fcntl(from[0], F_SETFD, FD_CLOEXEC);
    signal(SIGPIPE, SIG_IGN);
    rpc *r = xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    r->pid = pid; r->in = to[1]; r->out = from[0];
    r->wake = wake; r->ctx = ctx;
    pthread_mutex_init(&r->mtx, NULL);
    if (pthread_create(&r->reader, NULL, reader, r)) {
        close(r->in); close(r->out); kill(pid, SIGKILL); waitpid(pid, NULL, 0);
        pthread_mutex_destroy(&r->mtx); free(r);
        return NULL;
    }
    return r;
}

void rpc_send(rpc *r, const char *body) {
    char *framed = xprintf("Content-Length: %zu\r\n\r\n%s", strlen(body), body);
    const char *s = framed;
    size_t n = strlen(framed);
    while (n && r->in >= 0) {
        ssize_t k = write(r->in, s, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { close(r->in); r->in = -1; break; }   /* the child went away */
        s += k; n -= (size_t)k;
    }
    free(framed);
}

char *rpc_take(rpc *r) {
    pthread_mutex_lock(&r->mtx);
    char *raw = r->head < r->inbox.n ? r->inbox.v[r->head] : NULL;
    if (raw) {
        r->inbox.v[r->head++] = NULL;
        if (r->head == r->inbox.n) { sv_free(&r->inbox); r->head = 0; }
    }
    pthread_mutex_unlock(&r->mtx);
    return raw;
}

int rpc_alive(const rpc *r) {
    pthread_mutex_lock((pthread_mutex_t *)&r->mtx);
    int gone = r->gone;
    pthread_mutex_unlock((pthread_mutex_t *)&r->mtx);
    return !gone && r->in >= 0;
}

void rpc_stop(rpc *r, int wait_ms) {
    if (!r) return;
    if (r->in >= 0) close(r->in);
    int st;
    for (int i = 0; waitpid(r->pid, &st, WNOHANG) == 0; i++) {
        if (i >= wait_ms / 10) { kill(-r->pid, SIGKILL); kill(r->pid, SIGKILL); waitpid(r->pid, &st, 0); break; }
        struct timespec t = { 0, 10000000 };
        nanosleep(&t, NULL);
    }
    pthread_join(r->reader, NULL);
    close(r->out);
    sv_free(&r->inbox);
    pthread_mutex_destroy(&r->mtx);
    free(r);
}
