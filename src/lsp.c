/* lsp.c -- see lsp.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "lsp.h"
#include "rpc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct lsp {
    rpc            *r;
    int             next_id, init_id, ready, utf8;
    strv            outbox;           /* messages waiting for initialize's answer */
};

/* ---- URIs ---------------------------------------------------------------------- */

char *path_to_uri(const char *path) {
    buf b = { 0 };
    buf_adds(&b, "file://");
    int drive = ((path[0] | 0x20) >= 'a' && (path[0] | 0x20) <= 'z') && path[1] == ':';
    if (drive) { buf_addf(&b, "/%c:", path[0]); path += 2; }     /* C:/x -> file:///C:/x */
    for (const unsigned char *c = (const unsigned char *)path; *c; c++) {
        if (*c == '\\') buf_add(&b, "/", 1);
        else if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-_.~+", *c))
            buf_add(&b, (const char *)c, 1);
        else buf_addf(&b, "%%%02X", *c);
    }
    return b.s;
}

char *uri_to_path(const char *uri) {
    if (strncmp(uri, "file://", 7)) return NULL;
    const char *p = uri + 7;
    if (p[0] == '/' && ((p[1] | 0x20) >= 'a' && (p[1] | 0x20) <= 'z') && (p[2] == ':' || !strncmp(p + 2, "%3A", 3) || !strncmp(p + 2, "%3a", 3)))
        p++;                                           /* file:///C:/x -> C:/x */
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

/* ---- writing ---------------------------------------------------------------------- */

static void send_raw(lsp *l, const char *body, int force) {
    if (!l->ready && !force) sv_push(&l->outbox, body);
    else rpc_send(l->r, body);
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

lsp *lsp_start(char *const argv[], const char *root, const char *log, const char *options, void (*wake)(void *), void *ctx) {
    rpc *r = rpc_start(argv, log, wake, ctx);
    if (!r) return NULL;
    lsp *l = xmalloc(sizeof *l);
    memset(l, 0, sizeof *l);
    l->r = r;
    l->next_id = 1;

    char *uri = path_to_uri(root);
    buf p = { 0 };
    buf_addf(&p, "{\"processId\":%d,\"rootUri\":", (int)getpid());
    json_put_str(&p, uri);
    if (options && *options) buf_addf(&p, ",\"initializationOptions\":%s", options);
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
        char *raw = rpc_take(l->r);
        if (!raw) return NULL;
        json *j = json_parse(raw, strlen(raw));
        free(raw);
        if (!j) continue;                             /* garbled: skip it */
        if (!l->ready && json_num(json_get(j, "id"), -1) == l->init_id && !json_get(j, "method")) {
            l->ready = 1;                             /* now the rest can go */
            const char *enc = json_str(json_path(j, "result.capabilities.positionEncoding"), NULL);
            if (!enc) enc = json_str(json_path(j, "result.offsetEncoding"), NULL);
            l->utf8 = enc && !strcmp(enc, "utf-8");
            rpc_send(l->r, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");
            for (int i = 0; i < l->outbox.n; i++) rpc_send(l->r, l->outbox.v[i]);
            sv_free(&l->outbox);
        }
        return j;
    }
}

int lsp_ready(const lsp *l) { return l->ready; }
int lsp_utf8(const lsp *l) { return l->utf8; }
int lsp_alive(const lsp *l) { return rpc_alive(l->r); }

void lsp_stop(lsp *l) {
    if (!l) return;
    if (l->ready && rpc_alive(l->r)) {
        request(l, "shutdown", NULL, 1);
        rpc_send(l->r, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\",\"params\":{}}");
    }
    rpc_stop(l->r, 1000);                              /* a second to go */
    sv_free(&l->outbox);
    free(l);
}
