// json_test.c -- the JSON the language server sends
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "json"
#include "hxtests.h"
#include "json.h"

#include <stdlib.h>
#include <string.h>

static json *P(const char *s) { return json_parse(s, strlen(s)); }

HXTEST(parses_lsp_shapes) {
    json *j = P("{\"jsonrpc\":\"2.0\",\"id\":7,\"result\":{\"isIncomplete\":false,"
                "\"items\":[{\"label\":\" printf\",\"kind\":3,\"textEdit\":{\"range\":{\"start\":{\"line\":4,\"character\":2}}}},"
                "{\"label\":\"puts\",\"deprecated\":true,\"data\":null}]}}");
    HXREQUIRE(j);
    HXCHECK_EQ_INT(json_num(json_get(j, "id"), -1), 7);
    HXCHECK_EQ_INT(json_len(json_path(j, "result.items")), 2);
    HXCHECK_EQ_STR(json_str(json_path(j, "result.items.0.label"), NULL), " printf");
    HXCHECK_EQ_INT(json_num(json_path(j, "result.items.0.textEdit.range.start.character"), -1), 2);
    HXCHECK_EQ_INT(json_num(json_path(j, "result.items.1.deprecated"), 0), 1);
    HXCHECK(json_path(j, "result.items.1.data")->type == J_NULL);
    HXCHECK(json_path(j, "result.items.5") == NULL && json_path(j, "result.nope.x") == NULL);
    HXCHECK_EQ_INT(json_num(json_path(j, "result.isIncomplete"), 9), 0);
    json_free(j);
}

HXTEST(strings_and_numbers) {
    json *j = P("[\"a\\\"b\\\\c\\n\", \"\\u00e9\\u4e2d\", \"\\ud83d\\ude00\", -1.5e2, 0, true, false, null, [], {}]");
    HXREQUIRE(j && j->n == 10);
    HXCHECK_EQ_STR(json_str(json_at(j, 0), NULL), "a\"b\\c\n");
    HXCHECK_EQ_STR(json_str(json_at(j, 1), NULL), "\xc3\xa9\xe4\xb8\xad");
    HXCHECK_EQ_STR(json_str(json_at(j, 2), NULL), "\xf0\x9f\x98\x80");     /* a surrogate pair */
    HXCHECK_NEAR(json_num(json_at(j, 3), 0), -150, 1e-9);
    HXCHECK_EQ_INT(json_len(json_at(j, 8)), 0);
    HXCHECK(json_at(j, 9)->type == J_OBJ);
    json_free(j);
}

HXTEST(rejects_broken_json) {
    const char *bad[] = { "", "{", "[1,]", "{\"a\" 1}", "\"open", "[1] x", "{1:2}", "tru", NULL };
    for (int i = 0; bad[i]; i++) {
        json *j = P(bad[i]);
        if (j) hxtests_note("parsed what it shouldn't: %s", bad[i]);
        HXCHECK(j == NULL);
        json_free(j);
    }
    char deep[1000];
    memset(deep, '[', sizeof deep - 1);
    deep[sizeof deep - 1] = 0;
    HXCHECK(P(deep) == NULL);                          /* too deep: refused, not a stack overflow */
}

HXTEST(writes_escaped_strings) {
    buf b = { 0 };
    json_put_str(&b, "say \"hi\"\n\ttab\\ \x01");
    HXCHECK_EQ_STR(b.s, "\"say \\\"hi\\\"\\n\\ttab\\\\ \\u0001\"");
    json *j = json_parse(b.s, b.n);                  /* and it reads back */
    HXCHECK_EQ_STR(json_str(j, NULL), "say \"hi\"\n\ttab\\ \x01");
    json_free(j);
    buf_free(&b);
}

HXTESTS_MAIN()
