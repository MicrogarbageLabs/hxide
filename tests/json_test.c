// json_test.c -- the JSON the language server sends
#include "hxtest.h"
#include "json.h"

#include <stdlib.h>
#include <string.h>

static json *P(const char *s) { return json_parse(s, strlen(s)); }

TEST(parses_lsp_shapes) {
    json *j = P("{\"jsonrpc\":\"2.0\",\"id\":7,\"result\":{\"isIncomplete\":false,"
                "\"items\":[{\"label\":\" printf\",\"kind\":3,\"textEdit\":{\"range\":{\"start\":{\"line\":4,\"character\":2}}}},"
                "{\"label\":\"puts\",\"deprecated\":true,\"data\":null}]}}");
    REQUIRE(j);
    CHECK_EQ(json_num(json_get(j, "id"), -1), 7);
    CHECK_EQ(json_len(json_path(j, "result.items")), 2);
    CHECK_STR(json_str(json_path(j, "result.items.0.label"), NULL), " printf");
    CHECK_EQ(json_num(json_path(j, "result.items.0.textEdit.range.start.character"), -1), 2);
    CHECK_EQ(json_num(json_path(j, "result.items.1.deprecated"), 0), 1);
    CHECK(json_path(j, "result.items.1.data")->type == J_NULL);
    CHECK(json_path(j, "result.items.5") == NULL && json_path(j, "result.nope.x") == NULL);
    CHECK_EQ(json_num(json_path(j, "result.isIncomplete"), 9), 0);
    json_free(j);
}

TEST(strings_and_numbers) {
    json *j = P("[\"a\\\"b\\\\c\\n\", \"\\u00e9\\u4e2d\", \"\\ud83d\\ude00\", -1.5e2, 0, true, false, null, [], {}]");
    REQUIRE(j && j->n == 10);
    CHECK_STR(json_str(json_at(j, 0), NULL), "a\"b\\c\n");
    CHECK_STR(json_str(json_at(j, 1), NULL), "\xc3\xa9\xe4\xb8\xad");
    CHECK_STR(json_str(json_at(j, 2), NULL), "\xf0\x9f\x98\x80");     /* a surrogate pair */
    CHECK_NEAR(json_num(json_at(j, 3), 0), -150, 1e-9);
    CHECK_EQ(json_len(json_at(j, 8)), 0);
    CHECK(json_at(j, 9)->type == J_OBJ);
    json_free(j);
}

TEST(rejects_broken_json) {
    const char *bad[] = { "", "{", "[1,]", "{\"a\" 1}", "\"open", "[1] x", "{1:2}", "tru", NULL };
    for (int i = 0; bad[i]; i++) {
        json *j = P(bad[i]);
        if (j) hxtest__fail_str(__FILE__, __LINE__, "parsed what it shouldn't", bad[i], "");
        json_free(j);
    }
    char deep[1000];
    memset(deep, '[', sizeof deep - 1);
    deep[sizeof deep - 1] = 0;
    CHECK(P(deep) == NULL);                          /* too deep: refused, not a stack overflow */
}

TEST(writes_escaped_strings) {
    buf b = { 0 };
    json_put_str(&b, "say \"hi\"\n\ttab\\ \x01");
    CHECK_STR(b.s, "\"say \\\"hi\\\"\\n\\ttab\\\\ \\u0001\"");
    json *j = json_parse(b.s, b.n);                  /* and it reads back */
    CHECK_STR(json_str(j, NULL), "say \"hi\"\n\ttab\\ \x01");
    json_free(j);
    buf_free(&b);
}
