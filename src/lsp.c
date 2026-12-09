/* lsp.c -- see lsp.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "lsp.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct lsp {
    pid_t           pid;
    int             in, out;          /* the server's stdin (we write), stdout (we read) */
    pthread_t       reader;
    pthread_mutex_t mtx;
    strv            inbox;            /* raw messages read, oldest first (under mtx) */
    int             head;             /* the next one to take */
    int             gone;             /* the server's output ended (under mtx) */
    void          (*wake)(void *);
    void           *ctx;
    int             next_id, init_id, ready, utf8;
    strv            outbox;           /* framed messages waiting for initialize's answer */
};

/* ---- URIs ---------------------------------------------------------------------- */

char *path_to_uri(const char *path) {
    buf b = { 0 };
    buf_adds(&b, "file://");
    for (const unsigned char *c = (const unsigned char *)path; *c; c++) {
        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-_.~+", *c))
            buf_add(&b, (const char *)c, 1);
        else buf_addf(&b, "%%%02X", *c);
    }
    return b.s;
}

char *uri_to_path(const char *uri) {
    if (strncmp(uri, "file://", 7)) return NULL;
    const char *p = uri + 7;
    buf b = { 0 };
    buf_add(&b, "", 0);
    for (; *p; p++) {
        if (*p == '%' && p[1] && p[2]) {
            char h[3] = { p[1], p[2], 0 };
            char c = (char)strtol(h, NULL, 16);
            buf_add(&b, &c, 1);
            p += 2;
        } else buf_add(&b, p, 1);
    }
    return b.s;
}

/* ---- reading -------------------------------------------------------------------- */

static void *reader(void *arg) {
    lsp *l = arg;
    buf in = { 0 };
    char chunk[65536];
    for (;;) {
        ssize_t n = read(l->out, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        buf_add(&in, chunk, (size_t)n);
        int got = 0;
        for (;;) {                                    /* every whole message read so far */
            char *hdr_end = in.s ? strstr(in.s, "\r\n\r\n") : NULL;
            if (!hdr_end) break;
            size_t len = 0;
            const char *cl = strstr(in.s, "Content-Length:");
            if (!cl || cl > hdr_end) {                /* not a header we know: drop it */
                size_t skip = (size_t)(hdr_end + 4 - in.s);
                memmove(in.s, in.s + skip, in.n - skip + 1);
                in.n -= skip;
                continue;
            }
            len = (size_t)strtoul(cl + 15, NULL, 10);
            size_t start = (size_t)(hdr_end + 4 - in.s);
            if (in.n < start + len) break;
            char *msg = xmalloc(len + 1);
            memcpy(msg, in.s + start, len);
            msg[len] = 0;
            memmove(in.s, in.s + start + len, in.n - start - len + 1);
            in.n -= start + len;
            pthread_mutex_lock(&l->mtx);
            sv_push_own(&l->inbox, msg);
            pthread_mutex_unlock(&l->mtx);
            got = 1;
        }
        if (got && l->wake) l->wake(l->ctx);
    }
    buf_free(&in);
    pthread_mutex_lock(&l->mtx);
    l->gone = 1;
    pthread_mutex_unlock(&l->mtx);
    if (l->wake) l->wake(l->ctx);
    return NULL;
}

/* ---- writing ---------------------------------------------------------------------- */

static void write_all(lsp *l, const char *s, size_t n) {
    while (n && l->in >= 0) {
        ssize_t k = write(l->in, s, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) { close(l->in); l->in = -1; return; }   /* the server went away */
        s += k; n -= (size_t)k;
    }
}

static void send_raw(lsp *l, const char *body, int force) {
    char *framed = xprintf("Content-Length: %zu\r\n\r\n%s", strlen(body), body);
    if (!l->ready && !force) sv_push_own(&l->outbox, framed);
    else { write_all(l, framed, strlen(framed)); free(framed); }
}

static int request(lsp *l, const char *method, const char *params, int force) {
    int id = l->next_id++;
    buf b = { 0 };
    buf_addf(&b, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":", id);
    json_put_str(&b, method);
    buf_addf(&b, ",\"params\":%s}", params && *params ? params : "{}");
    send_raw(l, b.s, force);
    buf_free(&b);
    return id;
}

int lsp_request(lsp *l, const char *method, const char *params) { return request(l, method, params, 0); }

void lsp_notify(lsp *l, const char *method, const char *params) {
    buf b = { 0 };
    buf_adds(&b, "{\"jsonrpc\":\"2.0\",\"method\":");
    json_put_str(&b, method);
    buf_addf(&b, ",\"params\":%s}", params && *params ? params : "{}");
    send_raw(l, b.s, 0);
    buf_free(&b);
}

void lsp_reply(lsp *l, const json *id, const char *result) {
    buf b = { 0 };
    buf_adds(&b, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id && id->type == J_STR) json_put_str(&b, id->str);
    else buf_addf(&b, "%.0f", json_num(id, 0));
    buf_addf(&b, ",\"result\":%s}", result && *result ? result : "null");
    send_raw(l, b.s, 0);
    buf_free(&b);
}

/* ---- the session ------------------------------------------------------------------ */

lsp *lsp_start(char *const argv[], const char *root, const char *log, void (*wake)(void *), void *ctx) {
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
        setpgid(0, 0);                                /* Ctrl+C in a terminal is for hxide */
        execvp(argv[0], argv);
        _exit(127);
    }
    close(to[0]); close(from[1]);
    fcntl(to[1], F_SETFD, FD_CLOEXEC);
    fcntl(from[0], F_SETFD, FD_CLOEXEC);
    signal(SIGPIPE, SIG_IGN);
    lsp *l = xmalloc(sizeof *l);
    memset(l, 0, sizeof *l);
    l->pid = pid; l->in = to[1]; l->out = from[0];
    l->wake = wake; l->ctx = ctx;
    l->next_id = 1;
    pthread_mutex_init(&l->mtx, NULL);
    if (pthread_create(&l->reader, NULL, reader, l)) { close(l->in); close(l->out); kill(pid, SIGKILL); waitpid(pid, NULL, 0); free(l); return NULL; }

    char *uri = path_to_uri(root);
    buf p = { 0 };
    buf_addf(&p, "{\"processId\":%d,\"rootUri\":", (int)getpid());
    json_put_str(&p, uri);
    buf_adds(&p, ",\"clientInfo\":{\"name\":\"hxide\"},\"capabilities\":{"
                 "\"general\":{\"positionEncodings\":[\"utf-8\"]},"
                 "\"offsetEncoding\":[\"utf-8\"],"
                 "\"textDocument\":{"
                   "\"synchronization\":{\"didSave\":true},"
                   "\"completion\":{\"completionItem\":{\"snippetSupport\":false,\"documentationFormat\":[\"plaintext\"]},"
                                   "\"contextSupport\":true},"
                   "\"definition\":{},"
                   "\"publishDiagnostics\":{\"relatedInformation\":false}}}}");
    l->init_id = request(l, "initialize", p.s, 1);
    buf_free(&p);
    free(uri);
    return l;
}

json *lsp_take(lsp *l) {
    for (;;) {
        pthread_mutex_lock(&l->mtx);
        char *raw = l->head < l->inbox.n ? l->inbox.v[l->head] : NULL;
        if (raw) {
            l->inbox.v[l->head++] = NULL;
            if (l->head == l->inbox.n) { sv_free(&l->inbox); l->head = 0; }
        }
        pthread_mutex_unlock(&l->mtx);
        if (!raw) return NULL;
        json *j = json_parse(raw, strlen(raw));
        free(raw);
        if (!j) continue;                             /* garbled: skip it */
        if (!l->ready && json_num(json_get(j, "id"), -1) == l->init_id && !json_get(j, "method")) {
            l->ready = 1;                             /* now the rest can go */
            const char *enc = json_str(json_path(j, "result.capabilities.positionEncoding"), NULL);
            if (!enc) enc = json_str(json_path(j, "result.offsetEncoding"), NULL);
            l->utf8 = enc && !strcmp(enc, "utf-8");
            send_raw(l, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}", 1);
            for (int i = 0; i < l->outbox.n; i++) write_all(l, l->outbox.v[i], strlen(l->outbox.v[i]));
            sv_free(&l->outbox);
        }
        return j;
    }
}

int lsp_ready(const lsp *l) { return l->ready; }
int lsp_utf8(const lsp *l) { return l->utf8; }
int lsp_alive(const lsp *l) {
    pthread_mutex_lock((pthread_mutex_t *)&l->mtx);
    int gone = l->gone;
    pthread_mutex_unlock((pthread_mutex_t *)&l->mtx);
    return !gone && l->in >= 0;
}

void lsp_stop(lsp *l) {
    if (!l) return;
    if (l->ready && l->in >= 0) {
        request(l, "shutdown", NULL, 1);
        send_raw(l, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\",\"params\":{}}", 1);
    }
    if (l->in >= 0) close(l->in);
    int st;
    for (int i = 0; i < 100 && waitpid(l->pid, &st, WNOHANG) == 0; i++) {   /* a second to go */
        struct timespec t = { 0, 10000000 };
        nanosleep(&t, NULL);
        if (i == 99) { kill(l->pid, SIGKILL); waitpid(l->pid, &st, 0); }
    }
    pthread_join(l->reader, NULL);
    close(l->out);
    sv_free(&l->inbox);
    sv_free(&l->outbox);
    pthread_mutex_destroy(&l->mtx);
    free(l);
}
