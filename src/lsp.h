/* lsp.h -- a language server client (clangd, rust-analyzer): JSON-RPC over the server's stdin and
 * stdout, with Content-Length framing.
 *
 * A thread reads what the server says and calls `wake` (from that thread) when
 * there's something to take; the owner takes messages with lsp_take on its own
 * thread and writes with lsp_request / lsp_notify. Until the server has answered
 * `initialize`, what's sent waits in an outbox; the answer sends `initialized`
 * and then the rest. Positions are asked for in UTF-8 bytes, as the editor counts.
 */
#ifndef HXIDE_LSP_H
#define HXIDE_LSP_H

#include "json.h"

typedef struct lsp lsp;

/* argv[0] is looked up in $PATH; root is the project folder; the server's stderr goes to log (may be NULL);
   options (JSON, may be NULL) are the server's initializationOptions. */
lsp  *lsp_start(char *const argv[], const char *root, const char *log, const char *options,
                void (*wake)(void *ctx), void *ctx);
int   lsp_request(lsp *l, const char *method, const char *params_json);   /* the request's id */
void  lsp_notify(lsp *l, const char *method, const char *params_json);
void  lsp_reply(lsp *l, const json *id, const char *result_json);   /* to a request the server made */
json *lsp_take(lsp *l);           /* the next message, NULL if none yet; json_free it */
int   lsp_ready(const lsp *l);    /* initialize was answered */
int   lsp_alive(const lsp *l);    /* the server hasn't gone away */
int   lsp_utf8(const lsp *l);     /* the server agreed to UTF-8 columns */
void  lsp_stop(lsp *l);           /* shutdown, exit, wait a moment, then kill; frees l */

char *path_to_uri(const char *path);   /* file:///a%20b/c.c */
char *uri_to_path(const char *uri);    /* NULL if not a file: URI */

#endif
