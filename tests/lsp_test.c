// lsp_test.c -- the language server client, against tests/fake_lsp.py
#define _XOPEN_SOURCE 700
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "lsp"
#include "hxtests.h"
#include "lsp.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static json *wait_msg(lsp *l, const char *method, int id) {   /* up to 3 s */
    for (int i = 0; i < 300; i++) {
        json *j;
        while ((j = lsp_take(l))) {
            const char *m = json_str(json_get(j, "method"), NULL);
            if ((method && m && !strcmp(m, method)) || (!method && !m && json_num(json_get(j, "id"), -1) == id)) return j;
            if (m && !strcmp(m, "window/logMessage")) HXCHECK_EQ_STR(json_str(json_path(j, "params.message"), ""), "");   /* what the server says */
            json_free(j);
        }
        struct timespec t = { 0, 10000000 };
        nanosleep(&t, NULL);
    }
    return NULL;
}

static int woken;
static void wake(void *ctx) { (void)ctx; __atomic_add_fetch(&woken, 1, __ATOMIC_SEQ_CST); }

HXTEST(uris) {
    char *u = path_to_uri("/tmp/a b/c#1.c");
    HXCHECK_EQ_STR(u, "file:///tmp/a%20b/c%231.c");
    char *p = uri_to_path(u);
    HXCHECK_EQ_STR(p, "/tmp/a b/c#1.c");
    free(u); free(p);
    u = path_to_uri("C:/my code/a.c");                         /* Windows: a drive, three slashes */
    HXCHECK_EQ_STR(u, "file:///C:/my%20code/a.c");
    p = uri_to_path(u);
    HXCHECK_EQ_STR(p, "C:/my code/a.c");
    free(u); free(p);
    p = uri_to_path("file:///c%3A/x/b.h");                     /* the drive's colon escaped */
    HXCHECK_EQ_STR(p, "c:/x/b.h");
    free(p);
    HXCHECK(uri_to_path("https://x") == NULL);
}

HXTEST(talks_to_a_server) {
    if (!find_in_path("python3")) hxtests_skip("no python3");
    char *argv[] = { "python3", "tests/fake_lsp.py", NULL };
    lsp *l = lsp_start(argv, "/tmp/proj", NULL, NULL, wake, NULL);
    HXREQUIRE(l);
    /* sent before initialize is answered: it waits, and goes after initialized */
    lsp_notify(l, "textDocument/didOpen", "{\"textDocument\":{\"uri\":\"file:///tmp/proj/a.c\",\"languageId\":\"c\",\"version\":1,\"text\":\"int main(){\\n    int x;\\n}\"}}");
    int id = lsp_request(l, "textDocument/completion", "{\"textDocument\":{\"uri\":\"file:///tmp/proj/a.c\"},\"position\":{\"line\":1,\"character\":6}}");
    json *d = wait_msg(l, "textDocument/publishDiagnostics", 0);
    HXREQUIRE(d);
    HXCHECK(lsp_ready(l) && lsp_utf8(l));
    HXCHECK_EQ_STR(json_str(json_path(d, "params.diagnostics.0.message"), NULL), "unused variable 'x'");
    HXCHECK_EQ_INT(json_num(json_path(d, "params.diagnostics.0.severity"), 0), 2);
    json_free(d);
    json *c = wait_msg(l, NULL, id);
    HXREQUIRE(c);
    HXCHECK_EQ_INT(json_len(json_path(c, "result.items")), 2);
    HXCHECK_EQ_STR(json_str(json_path(c, "result.items.0.textEdit.newText"), NULL), "printf");
    HXCHECK_EQ_INT(json_num(json_path(c, "result.items.0.textEdit.range.start.character"), -1), 4);
    json_free(c);
    id = lsp_request(l, "textDocument/definition", "{}");
    json *def = wait_msg(l, NULL, id);
    HXREQUIRE(def);
    char *path = uri_to_path(json_str(json_path(def, "result.0.uri"), ""));
    HXCHECK_EQ_STR(path, "/tmp/x y/def.h");
    free(path);
    json_free(def);
    HXCHECK(woken > 0);
    HXCHECK(lsp_alive(l));
    lsp_stop(l);                                     /* shutdown and exit: it goes by itself */
}

HXTEST(a_server_that_is_not_there) {
    char *argv[] = { "no-such-language-server", NULL };
    lsp *l = lsp_start(argv, "/tmp", NULL, NULL, NULL, NULL);
    HXCHECK(l == NULL);                                /* it's looked for before anything starts */
    lsp_stop(l);
}

HXTESTS_MAIN()
