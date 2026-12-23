#!/bin/sh
# run.sh HXIDE -- builds throwaway projects with hxide and checks what it does.
# Uses clang if it's installed, else gcc (HXIDE_CC / HXIDE_CXX override).
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
HX=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
if [ -z "${HXIDE_CC:-}" ]; then
    if command -v clang >/dev/null; then HXIDE_CC=clang; HXIDE_CXX=clang++; else HXIDE_CC=gcc; HXIDE_CXX=g++; fi
fi
export HXIDE_CC HXIDE_CXX
T=$(mktemp -d /tmp/hxide-run-XXXXXX)
trap 'rm -rf "$T"' EXIT
pass=0 fail=0
ok()  { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL: $*"; }
check() { if eval "$1"; then ok; else bad "$2"; fi; }

# ---- a C program: building, rebuilding only what changed ---------------------------
P=$T/hello; mkdir -p $P/src $P/include && cd $P
"$HX" init hello >/dev/null
sed -i 's/^# incdir  = include/incdir = include/' hello.hxproj
printf '#define GREETING "hi"\n' > include/greet.h
printf '#include <stdio.h>\n#include "greet.h"\nint twice(int);\nint main(void) { printf("%%s %%d\\n", GREETING, twice(21)); return 0; }\n' > src/main.c
printf 'int twice(int x) { return 2 * x; }\n' > src/twice.c
out=$("$HX" build 2>&1); check '[ $? -eq 0 ]' "first build: $out"
check '[ "$(dist/debug/hello)" = "hi 42" ]' "the program runs"
check '[ -f build/obj/debug/src/main.c.o ] && [ -f build/compile_commands.json ]' "objects and compile_commands.json where expected"
check 'grep -q "\"file\": \"src/twice.c\"" build/compile_commands.json' "compile_commands lists the sources"
out=$("$HX" build 2>&1); check 'echo "$out" | grep -q "0 compiled, 2 up to date"' "nothing changed, nothing built: $out"
printf 'int twice(int x) { int unused = 1; return 2 * x; }\n' > src/twice.c
"$HX" build >/dev/null 2>&1
out=$("$HX" build 2>&1); check 'echo "$out" | grep -q "src/twice.c:1:.*unused" && echo "$out" | grep -q "0 compiled"' "warnings of up-to-date files are shown again: $out"
printf 'int twice(int x) { return 2 * x; }\n' > src/twice.c
"$HX" build >/dev/null 2>&1
sleep 0.01; touch include/greet.h
out=$("$HX" build 2>&1); check 'echo "$out" | grep -q "1 compiled, 1 up to date"' "a header change rebuilds only its user: $out"
sed -i 's/^cflags  = -Wall -Wextra/cflags  = -Wall -Wextra -DEXTRA/' hello.hxproj
out=$("$HX" build 2>&1); check 'echo "$out" | grep -q "2 compiled"' "changed flags rebuild everything: $out"
out=$("$HX" rebuild 2>&1); check 'echo "$out" | grep -q "2 compiled, 0 up to date" && [ "$(dist/debug/hello)" = "hi 42" ]' "rebuild compiles everything again: $out"
out=$("$HX" build release 2>&1); check '[ -x dist/release/hello ] && [ -d build/obj/release/src ]' "release goes to its own directories: $out"
check 'grep -q -- "-O2" build/obj/release/src/main.c.o.cmd 2>/dev/null || grep -q -- "-O2" build/obj/release/src/main.c.cmd' "release uses release flags"

# ---- a compile error, then the fix -------------------------------------------------
printf 'int twice(int x) { return 2 * x }\n' > src/twice.c
out=$("$HX" build 2>&1); rc=$?
check '[ $rc -ne 0 ]' "a compile error fails the build"
check 'echo "$out" | grep -q "src/twice.c:1"' "the error says where: $out"
printf 'int twice(int x) { return 2 * x; }\n' > src/twice.c
out=$("$HX" build 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "1 compiled"' "after the fix it builds again: $out"

# ---- excluding files -----------------------------------------------------------------
mkdir -p old && printf 'this is not C\n' > old/broken.c && printf 'int keep_me(void) { return 7; }\n' > old/keep.c
sed -i '/^name /a exclude = old/**' hello.hxproj
out=$("$HX" build 2>&1); check '[ $? -eq 0 ]' "an excluded broken file isn't built: $out"
sed -i '/^exclude = old/a exclude = !old/keep.c' hello.hxproj
out=$("$HX" files); check 'echo "$out" | grep -q "^src      old/keep.c" && echo "$out" | grep -q "^excluded old/broken.c"' "! brings one back: $out"
out=$("$HX" build 2>&1); check '[ $? -eq 0 ] && [ -f build/obj/debug/old/keep.c.o ]' "and it's built: $out"

printf '[release]\nexclude = x\n' >> hello.hxproj
out=$("$HX" build 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "hello.hxproj:[0-9]*: only cflags"' "a project key in a config section is an error, with its line: $out"
sed -i '$d' hello.hxproj; sed -i '$d' hello.hxproj

# ---- C and C++ together link with the C++ compiler --------------------------------
P=$T/mixed; mkdir -p $P && cd $P
printf 'name = mixed\n' > mixed.hxproj
printf '#include <string>\nextern "C" int len(const char *s) { return (int)std::string(s).size(); }\n' > len.cpp
printf '#include <stdio.h>\nint len(const char *);\nint main(void) { printf("%%d\\n", len("hello")); return 0; }\n' > main.c
out=$("$HX" build 2>&1); check '[ $? -eq 0 ] && [ "$(dist/debug/mixed)" = "5" ]' "C and C++ in one program: $out"

# ---- libraries -------------------------------------------------------------------------
P=$T/lib; mkdir -p $P && cd $P
printf 'name = util\nkind = lib\n' > util.hxproj
printf 'int add(int a, int b) { return a + b; }\n' > add.c
out=$("$HX" build 2>&1); check '[ $? -eq 0 ] && [ -f dist/debug/libutil.a ]' "a static library: $out"
sed -i 's/kind = lib/kind = shared/' util.hxproj
out=$("$HX" build 2>&1); check '[ $? -eq 0 ] && [ -f dist/debug/libutil.so ] && grep -q -- -fPIC build/obj/debug/add.c.cmd' "a shared library, built with -fPIC: $out"

# ---- unit tests --------------------------------------------------------------------------
P=$T/tested; mkdir -p $P/src $P/tests && cd $P
printf 'name = tested\n' > tested.hxproj
printf 'int add(int a, int b) { return a + b; }\n' > src/add.c
printf '#include <stdio.h>\nint add(int, int);\nint main(void) { printf("%%d\\n", add(1, 2)); return 0; }\n' > src/main.c
cat > tests/add_test.c <<'EOF'
#include "hxtest.h"
#include <stddef.h>
#include <unistd.h>
int add(int, int);
TEST(adds) { CHECK_EQ(add(2, 2), 4); CHECK_STR("a", "a"); CHECK_NEAR(0.1 + 0.2, 0.3, 1e-12); }
TEST(wrong) { CHECK_EQ(add(2, 2), 5); CHECK(1); }
TEST(crashes) { volatile int *p = NULL; *p = 1; }
TEST(hangs) { for (;;) pause(); }
TEST(skips) { SKIP("not here"); }
TEST(require_stops) { REQUIRE(0); CHECK_EQ(1, 2); }
EOF
out=$(HXTEST_TIMEOUT=1 "$HX" test --junit results.xml 2>&1); rc=$?
check '[ $rc -eq 1 ]' "failing tests exit 1 (got $rc): $out"
check '[ "$(dist/debug/tested)" = "3" ]' "the program is still built, with its main"
check 'echo "$out" | grep -q "1 passed, 3 failed, 2 crashed, 1 skipped" || echo "$out" | grep -q "1 passed, 2 failed, 2 crashed, 1 skipped"' "counts: $out"
check 'echo "$out" | grep -q "wrong (tests/add_test.c:6): tests/add_test.c:6: CHECK_EQ(add(2, 2), 5) failed: 4 != 5"' "a failure says what and where: $out"
check 'echo "$out" | grep -q "hangs.*timed out after 1 s"' "a hang times out: $out"
check 'echo "$out" | grep -q "crashes.*signal 11"' "a crash is caught: $out"
check 'echo "$out" | grep -q "require_stops.*REQUIRE(0)" && ! echo "$out" | grep -q "CHECK_EQ(1, 2)"' "REQUIRE stops the test: $out"
check '[ -f results.xml ] && grep -q "tests=\"6\" failures=\"2\" errors=\"2\" skipped=\"1\"" results.xml' "JUnit XML: $(cat results.xml 2>/dev/null | head -3)"
check 'grep -q "<failure message=\"tests/add_test.c:6: CHECK_EQ(add(2, 2), 5) failed: 4 != 5\"" results.xml' "JUnit failure message"
out=$("$HX" test --filter adds 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "1 passed, 0 failed"' "a filter runs only matching tests: $out"
check 'grep -q "\"file\": \"tests/add_test.c\"" build/compile_commands.json' "test sources are in compile_commands.json too"

# ---- clean -------------------------------------------------------------------------------
"$HX" build release >/dev/null 2>&1
"$HX" clean release >/dev/null
check '[ ! -d dist/release ] && [ ! -d build/obj/release ] && [ -d dist/debug ]' "clean release keeps debug"
"$HX" clean >/dev/null
check '[ ! -d build ] && [ ! -d dist ]' "clean removes build/ and dist/"
"$HX" build >/dev/null 2>&1; mkdir -p dist && printf 'mine\n' > dist/README-linux.txt
"$HX" clean >/dev/null
check '[ ! -d build ] && [ ! -d dist/debug ] && [ "$(cat dist/README-linux.txt)" = "mine" ]' "clean leaves the project's own files in dist/"
rm -r dist

# ---- a Rust project, built by cargo (when it's installed) --------------------------------
. "$HOME/.cargo/env" 2>/dev/null
C_DIR=$PWD
if command -v cargo >/dev/null; then
    P=$T/rusty; mkdir -p $P/src $P/tests $P/inner && cd $P
    printf '[package]\nname = "rusty"\nversion = "0.1.0"\nedition = "2021"\n' > Cargo.toml
    printf 'pub fn double(x: i32) -> i32 { x * 2 }\n\n#[cfg(test)]\nmod tests {\n    #[test]\n    fn doubles() { assert_eq!(super::double(2), 4); }\n    #[test]\n    fn wrong() { assert_eq!(super::double(2), 5); }\n}\n' > src/lib.rs
    printf 'fn main() { println!("{}", rusty::double(21)); }\n' > src/main.rs
    printf '#[test]\nfn outside() { assert!(rusty::double(1) == 2); }\n' > tests/it.rs
    out=$(cd inner && "$HX" build 2>&1); check '[ $? -eq 0 ] && [ "$(dist/debug/rusty)" = "42" ]' "a Cargo.toml is a project; the program goes to dist/debug: $out"
    check '[ -d build/cargo/debug ] && [ ! -d target ]' "cargo works in build/cargo, not target/"
    out=$("$HX" build 2>&1); check 'echo "$out" | grep -q "0 compiled, 2 up to date"' "nothing changed, nothing built: $out"
    out=$("$HX" files); check 'echo "$out" | grep -q "^src      src/lib.rs" && echo "$out" | grep -q "^test     tests/it.rs"' "files: $out"
    out=$("$HX" test --junit rs.xml 2>&1); rc=$?
    check '[ $rc -eq 1 ]' "a failing Rust test exits 1 (got $rc): $out"
    check 'echo "$out" | grep -q "^src/lib.rs:8: test tests::wrong failed: assertion .left == right. failed; left: 4; right: 5"' "the failure says where it panicked: $out"
    check 'echo "$out" | grep -q "2 passed, 1 failed, 0 crashed, 0 skipped"' "counts: $out"
    check 'grep -q "tests=\"3\" failures=\"1\"" rs.xml && grep -q "name=\"outside\" classname=\"tests/it.rs\"" rs.xml' "JUnit from cargo test: $(head -3 rs.xml 2>/dev/null)"
    out=$("$HX" test --filter doubles 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "1 passed, 0 failed"' "a filter goes to the tests: $out"
    printf 'fn main() { println!("{}", rusty::double(21)) }\nfn x() -> i32 { "no" }\n' > src/main.rs
    out=$("$HX" build 2>&1); rc=$?
    check '[ $rc -ne 0 ] && echo "$out" | grep -q "^src/main.rs:2:17: error\[E0308\]"' "a Rust error fails the build and says where: $out"
    printf 'fn main() { println!("{}", rusty::double(21)); }\n' > src/main.rs
    out=$("$HX" build release 2>&1); check '[ "$(dist/release/rusty)" = "42" ] && [ -d build/cargo/release ]' "release: $out"
    "$HX" clean release >/dev/null 2>&1
    check '[ ! -d dist/release ] && [ ! -d build/cargo/release ] && [ -x dist/debug/rusty ]' "clean release keeps debug"
    out=$("$HX" rebuild 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "2 compiled, 0 up to date"' "rebuild builds it all again: $out"
    "$HX" clean >/dev/null 2>&1
    check '[ ! -d build ] && [ ! -d dist ]' "clean removes build/ and dist/"
else
    echo "run.sh: no cargo, so the Rust checks are skipped"
fi
cd "$C_DIR"

# ---- variants (targets), configs of your own, folders from outside -------------------
V=$T/var; mkdir -p $V/app/src/pro $V/app/tests $V/common && cd $V/app
printf '#include <stdio.h>\nvoid greet(const char *w) { printf("hello %%s\\n", w); }\n' > ../common/greet.c
printf 'void greet(const char *);\nvoid extra(void);\nint main(void) {\n#ifdef PRO\n    greet("pro"); extra();\n#else\n    greet("basic");\n#endif\n    return 0;\n}\n' > src/main.c
printf '#include <stdio.h>\nvoid extra(void) { puts("extra"); }\n' > src/pro/extra.c
printf '#include "hxtest.h"\nTEST(it_runs) { CHECK(1); }\n' > tests/t.c
printf 'name = w\nfolder = src tests ../common\n[config size]\ncflags = -Os\n[target basic]\nexclude = src/pro/**\n[target pro]\ndefines = PRO\n' > w.hxproj
out=$("$HX" targets); check 'echo "$out" | grep -q "^target   basic  (the default)" && echo "$out" | grep -q "^config   size"' "targets lists them: $out"
out=$("$HX" files); check 'echo "$out" | grep -q "^src      ../common/greet.c" && echo "$out" | grep -q "^excluded src/pro/extra.c"' "the first target is the default, and folders come from outside: $out"
out=$("$HX" build --all-targets 2>&1); check '[ $? -eq 0 ] && [ "$(dist/basic/debug/w)" = "hello basic" ] && [ "$(dist/pro/debug/w | tr "\n" " ")" = "hello pro extra " ]' "--all-targets builds each into dist/TARGET/CONFIG: $out"
check '[ -f build/obj/pro/debug/ext/up/common/greet.c.o ]' "each target's objects are its own"
out=$("$HX" build size -t pro 2>&1); check '[ $? -eq 0 ] && grep -q -- "-Os" build/obj/pro/size/src/main.c.cmd' "a config of your own: $out"
out=$("$HX" test -t pro 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "1 passed" && [ -f build/pro/debug/test-results.jsonl ]' "test a target: $out"
out=$("$HX" build -t max 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "no target .max. (it has basic, pro)"' "an unknown target is named: $out"
out=$("$HX" build fast 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "no config .fast. (debug, release, size)"' "an unknown config is named: $out"
"$HX" clean -t pro >/dev/null 2>&1
check '[ ! -d dist/pro ] && [ -x dist/basic/debug/w ]' "clean -t takes one target's away"
cd "$C_DIR"

# ---- tests written with hxci's hxtests.h ---------------------------------------------
HXCI_INC=${HXCI_INCLUDE:-$(ls -d "$REPO"/../hxci/include "$REPO"/examples/*/lib/hxci/include 2>/dev/null | head -1)}
if [ -n "$HXCI_INC" ] && [ -f "$HXCI_INC/hxtests.h" ]; then
    H=$T/hxci; mkdir -p $H/src $H/tests && cd $H
    printf 'name = calc\nincdir = src %s\n' "$HXCI_INC" > calc.hxproj
    printf 'int add(int a, int b) { return a + b; }\n' > src/calc.c
    printf 'int add(int, int);\nint main(void) { return add(1, 1) - 2; }\n' > src/main.c
    cat > tests/calc_test.c <<'EOT'
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"
#include <stdio.h>
int add(int, int);
HXTEST(writes, .outputs = 1) { char p[1024]; snprintf(p, sizeof p, "%s/n", hxtests_dir()); FILE *f = fopen(p, "w"); HXREQUIRE(f); fputs("5", f); fclose(f); }
HXTEST(reads, .deps = { "writes" }) { char p[1024], s[4] = ""; snprintf(p, sizeof p, "%s/n", hxtests_dep_dir("writes")); FILE *f = fopen(p, "r"); HXREQUIRE(f); fgets(s, 4, f); fclose(f); HXCHECK_EQ_STR(s, "5"); }
HXTEST(wrong) { HXCHECK_EQ_INT(add(2, 2), 5); }
HXTEST(after, .deps = { "wrong" }) { HXCHECK(1); }
HXTEST(slow, .timeout_ms = 200) { for (;;) {} }
HXTESTS_MAIN()
EOT
    out=$("$HX" test --junit hx.xml 2>&1); rc=$?
    check '[ $rc -eq 1 ] && [ -x build/debug/run_tests_calc ]' "hxtests.h tests build into run_tests_NAME and fail (got $rc): $out"
    check 'echo "$out" | grep -q "2 passed, 1 failed, 1 crashed, 0 skipped, 1 blocked"' "counts, with blocked: $out"
    check 'echo "$out" | grep -q "^PASS    calc/reads" && echo "$out" | grep -q "^BLOCKED calc/after (calc/wrong didn.t pass)"' "a dependency's output is read, and a failed one blocks: $out"
    check 'echo "$out" | grep -q "^        tests/calc_test.c:7: check failed: add(2, 2) == 5 \[4 vs 5\]"' "where the assert failed: $out"
    check 'echo "$out" | grep -q "^TIMEOUT calc/slow"' "its own timeout: $out"
    check 'grep -q "<skipped message=\"calc/wrong didn.t pass\"/>" hx.xml' "JUnit: blocked is skipped"
    out=$("$HX" test --filter reads 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "2 passed, 0 failed"' "a filter brings what it needs: $out"

    # a library's way: a test binary per file (each has HXTESTS_MAIN), a helper they share, env =
    M=$T/multi; mkdir -p $M/src $M/tests && cd $M
    printf 'name = lib\nkind = lib\nincdir = src %s\nenv = HX_MODE=yes ASAN_OPTIONS=detect_leaks=0\n' "$HXCI_INC" > lib.hxproj
    printf 'int twice(int a) { return 2 * a; }\n' > src/lib.c
    printf 'int helper(void) { return 7; }\n' > tests/helper.c
    printf '#define HXTESTS_IMPLEMENTATION\n#include "hxtests.h"\n#include <stdlib.h>\n#include <string.h>\nint twice(int);\nint helper(void);\nHXTEST(doubles) { HXCHECK_EQ_INT(twice(helper()), 14); }\nHXTEST(env) { const char *m = getenv("HX_MODE"); HXREQUIRE(m); HXCHECK_EQ_STR(m, "yes"); }\nHXTESTS_MAIN()\n' > tests/first.c
    printf '#define HXTESTS_IMPLEMENTATION\n#include "hxtests.h"\nint twice(int);\nHXTEST(later, .deps = { "first/doubles" }) { HXCHECK_EQ_INT(twice(0), 0); }\nHXTEST(broken) { HXCHECK_EQ_INT(twice(1), 3); }\nHXTEST(after_broken, .deps = { "broken" }) { HXCHECK(1); }\nHXTESTS_MAIN()\n' > tests/second.c
    out=$(HX_MODE=no "$HX" test 2>&1); rc=$?
    check '[ $rc -eq 1 ] && [ -x build/debug/run_tests_first ] && [ -x build/debug/run_tests_second ] && [ ! -e build/debug/run_tests_lib ]' "a test file with HXTESTS_MAIN is a binary of its own (got $rc): $out"
    check 'echo "$out" | grep -q "^PASS    first/doubles" && echo "$out" | grep -q "^PASS    second/later"' "a helper file is in every binary, and a dependency in another binary runs first: $out"
    check 'echo "$out" | grep -q "^PASS    first/env"' "env = is set for the tests, over what was there: $out"
    check 'echo "$out" | grep -q "3 passed, 1 failed, 0 crashed, 0 skipped, 1 blocked" && echo "$out" | grep -q "^BLOCKED second/after_broken"' "the binaries are counted as one run: $out"
    out=$("$HX" test --filter later 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^PASS    first/doubles" && echo "$out" | grep -q "2 passed, 0 failed"' "a filter brings what it needs from another binary: $out"
    # tests across targets, as one set: like a GPU test that needs a headless test to pass first
    X=$T/across; mkdir -p $X/src $X/tests && cd $X
    printf 'name = x\nkind = lib\nincdir = %s\nenv = WHO=top\n[target headless]\nexclude = tests/gpu.c\nenv = MODE=headless\n[target window]\nexclude = tests/ui.c\nenv = MODE=window\n[target win]\ncflags = -DBROKEN\nexclude = tests/\n' "$HXCI_INC" > x.hxproj
    printf '#ifdef BROKEN\n#error not for tests\n#endif\nint one(void) { return 1; }\n' > src/x.c
    printf '#define HXTESTS_IMPLEMENTATION\n#define HXTESTS_SUITE "ui"\n#include "hxtests.h"\n#include <stdlib.h>\n#include <string.h>\nHXTEST(surfaces) { HXCHECK_EQ_STR(getenv("MODE"), "headless"); }\nHXTESTS_MAIN()\n' > tests/ui.c
    printf '#define HXTESTS_IMPLEMENTATION\n#define HXTESTS_SUITE "gpu"\n#include "hxtests.h"\n#include <stdlib.h>\n#include <string.h>\nHXTEST(drawn, .deps = { "ui/surfaces" }) { HXCHECK_EQ_STR(getenv("MODE"), "window"); HXCHECK_EQ_STR(getenv("WHO"), "top"); }\nHXTESTS_MAIN()\n' > tests/gpu.c
    out=$("$HX" test -t window 2>&1); check '[ $? -eq 1 ] && echo "$out" | grep -q "^BLOCKED gpu/drawn (ui/surfaces isn.t in any test program built (another target.s? test --all-targets runs them together))"' "one target's test needing another's is blocked, saying why: $out"
    out=$("$HX" test --all-targets 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^== every target.s tests, as one set" && echo "$out" | grep -q "^2 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked"' "--all-targets runs every target's tests as one set, each with its env =: $out"
    check 'echo "$out" | grep -A1 "^== win" | grep -q "^no tests" && [ ! -d build/obj/win ]' "a target with no tests isn't built for them"
    cd $M
    printf 'env = NOEQUALS\n' >> lib.hxproj
    out=$("$HX" test 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "lib.hxproj:5: env takes NAME=VALUE"' "a bad env = is an error with its line: $out"
    cd "$C_DIR"
else
    echo "run.sh: no hxtests.h (set HXCI_INCLUDE), so the hxci checks are skipped"
fi

# ---- Windows tests under wine ------------------------------------------------------------------
if [ -n "$HXCI_INC" ] && command -v x86_64-w64-mingw32-gcc >/dev/null && command -v wine >/dev/null; then
    W=$T/win; mkdir -p $W/src $W/tests && cd $W
    printf 'name = calc\nkind = lib\ncc = x86_64-w64-mingw32-gcc\nldflags = -static\nincdir = src %s\n' "$HXCI_INC" > calc.hxproj
    printf 'int add(int a, int b) { return a + b; }\n' > src/calc.c
    cat > tests/calc_test.c <<'EOT'
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"
#include <stdio.h>
#include <windows.h>
int add(int, int);
HXTEST(on_windows) { OSVERSIONINFOA v = { sizeof v }; HXCHECK(GetVersionExA(&v)); }
HXTEST(writes, .outputs = 1) { char p[1024]; snprintf(p, sizeof p, "%s/n", hxtests_dir()); FILE *f = fopen(p, "w"); HXREQUIRE(f); fputs("5", f); fclose(f); }
HXTEST(reads, .deps = { "writes" }) { char p[1024], s[4] = ""; snprintf(p, sizeof p, "%s/n", hxtests_dep_dir("writes")); FILE *f = fopen(p, "r"); HXREQUIRE(f); fgets(s, 4, f); fclose(f); HXCHECK_EQ_STR(s, "5"); }
HXTEST(wrong) { HXCHECK_EQ_INT(add(2, 2), 5); }
HXTEST(after, .deps = { "wrong" }) { HXCHECK(1); }
HXTEST(crashes) { volatile int *p = 0; *p = 1; }
HXTEST(slow, .timeout_ms = 200) { Sleep(60000); }
HXTESTS_MAIN()
EOT
    out=$("$HX" test 2>&1); rc=$?
    check '[ $rc -eq 1 ] && echo "$out" | grep -q "^running build/debug/run_tests_calc.exe under wine"' "a Windows target's tests run under wine (got $rc): $out"
    check 'echo "$out" | grep -q "^PASS    calc/on_windows" && echo "$out" | grep -q "^PASS    calc/reads"' "under Windows, a dependency's output read through a Linux path: $out"
    check 'echo "$out" | grep -q "^        tests/calc_test.c:9: check failed: add(2, 2) == 5 \[4 vs 5\]" && echo "$out" | grep -q "^BLOCKED calc/after"' "a failed check's place, and what it blocks: $out"
    check 'echo "$out" | grep -q "^CRASH   calc/crashes" && echo "$out" | grep -q "^TIMEOUT calc/slow"' "a crash and a timeout, under wine: $out"
    check 'echo "$out" | grep -q "3 passed, 1 failed, 2 crashed, 0 skipped, 1 blocked"' "the counts: $out"
    out=$(HXIDE_WINE=none "$HX" test 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "is a Windows program: install wine"' "HXIDE_WINE=none leaves them alone: $out"
    cd "$C_DIR"
else
    echo "run.sh: no hxtests.h, MinGW-w64 or wine, so Windows tests under wine are skipped"
fi

# ---- the example: an hxui program with hxci tests, in variants ----------------------
E=$T/thermostat; cp -r "$REPO/examples/thermostat" $E && rm -rf $E/build $E/dist $E/.hxide && cd $E
out=$("$HX" test -t basic 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "6 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked"' "the example's basic variant passes its tests: $out"
out=$("$HX" test -t pro 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^PASS    thermostat/boost_heats_then_hands_back"' "its pro variant has a test of its own: $out"
sed -i 's/^#define BAND 0.3 /#define BAND 3.0 /' src/thermo.c
out=$("$HX" test -t basic 2>&1); check '[ $? -eq 1 ] && echo "$out" | grep -q "^BLOCKED thermostat/holds_the_setpoint (thermostat/simulate_a_day was blocked)"' "the tutorial's broken BAND blocks what depends on it: $out"
if command -v x86_64-w64-mingw32-gcc >/dev/null; then
    out=$("$HX" build release -t pro-windows 2>&1); check '[ $? -eq 0 ] && [ -f dist/pro-windows/release/thermostat.exe ]' "the Windows variant cross-compiles with its own cc, HXIDE_CC or not: $out"
    if command -v wine >/dev/null; then
        sed -i 's/^#define BAND 3.0 /#define BAND 0.3 /' src/thermo.c
        out=$("$HX" test -t pro-windows 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^7 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked"' "... and passes its tests under wine: $out"
        sed -i 's/^#define BAND 0.3 /#define BAND 3.0 /' src/thermo.c
    fi
else
    echo "run.sh: no MinGW-w64, so the example's Windows build is skipped"
fi

# ---- Keil µVision: one target per variant, and a second export keeps what µVision set ------------
sed -i 's/^#define BAND 3.0 /#define BAND 0.3 /' src/thermo.c
out=$("$HX" keil release 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^wrote .*thermostat.uvprojx: basic, pro, pro-windows (release.s flags)"' "keil writes a .uvprojx with every target: $out"
check 'echo "$out" | grep -q "^note: libs = m dl pthread gdi32 user32 aren.t exported"' "keil says what it left out, once: $out"
kx() { python3 -c "
import sys, xml.dom.minidom as m
d = m.parse('thermostat.uvprojx')
for t in d.getElementsByTagName('Target'):
    v = lambda n, e=t: ''.join(c.data for c in e.getElementsByTagName(n)[0].childNodes)
    c = t.getElementsByTagName('Cads')[0]
    print(v('TargetName'), v('Device'), v('Define', c), v('IncludePath', c), v('MiscControls', c), sep='|')
    for g in t.getElementsByTagName('Group'):
        print('  ' + v('GroupName', g), *[v('FilePath', f) for f in g.getElementsByTagName('File')])
for i in d.getElementsByTagName('targetInfo'): print('rte', i.getAttribute('name'))
"; }
out=$(kx 2>&1); check 'echo "$out" | grep -q "^pro|.*|THERMO_PRO, NDEBUG|.\\\\src;.\\\\lib\\\\hxui\\\\include;.\\\\lib\\\\hxci\\\\include|-Wall -Wextra -O2 -std=c17$"' "a target's defines, include paths and flags, in µVision's fields: $out"
check 'echo "$out" | grep -A2 "^pro-windows" | grep -q "plat_win32.c" && ! echo "$out" | grep -A2 "^pro-windows" | grep -q "plat_x11.c" && ! echo "$out" | grep -q tests'"'"'\\\\'"'" "each target has its own files, and no tests: $out"
# what µVision would do: pick a device for basic, add RTE components, a target of its own; Windows line ends
python3 - <<'EOF'
s = open('thermostat.uvprojx').read()
s = s.replace('<Device></Device>', '<Device>STM32F407VGTx</Device>', 1)
s = s.replace('        <Group>\n          <GroupName>lib', '        <Group>\n          <GroupName>::CMSIS</GroupName>\n        </Group>\n        <Group>\n          <GroupName>lib', 1)
s = s.replace('  </Targets>\n', '  </Targets>\n\n  <RTE>\n    <components>\n      <component Cclass="CMSIS" Cgroup="CORE">\n        <targetInfos>\n          <targetInfo name="basic"/>\n        </targetInfos>\n      </component>\n    </components>\n  </RTE>\n')
a = s.index('    <Target>'); b = s.index('    </Target>\n') + len('    </Target>\n')
s = s[:b] + s[a:b].replace('<TargetName>basic<', '<TargetName>bench<') + s[b:]
open('thermostat.uvprojx', 'w', newline='\r\n').write(s)
EOF
printf '\n[target eco]\ndefines = THERMO_BASIC ECO_MODE\nexclude = !lib/hxui/src/plat_x11.c\n' >> thermostat.hxproj
out=$("$HX" keil 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^updated .*: basic, pro, pro-windows, eco (debug.s flags)" && echo "$out" | grep -q "^added target eco" && echo "$out" | grep -q "^note: kept µVision.s target .bench."' "keil updates the file, adds the new target and keeps µVision's own: $out"
out=$(kx 2>&1); check 'echo "$out" | grep -q "^eco|STM32F407VGTx|THERMO_BASIC, ECO_MODE|" && echo "$out" | grep -q "^rte eco"' "a new target copies the device and RTE components of the first with a device: $out"
check 'echo "$out" | grep -q "^basic|STM32F407VGTx|THERMO_BASIC|.*-O0 -g3" && [ "$(echo "$out" | grep -c "^  ::CMSIS")" = 5 ] && echo "$out" | grep -q "^bench|"' "the device, the RTE group and µVision's target survive: $out"
check 'echo "$out" | grep -q "^pro-windows|STM32F407VGTx|THERMO_PRO|" && echo "$out" | grep -q "^rte pro-windows"' "a target with no device yet takes the first one's: $out"
cr=$(printf '\r'); check '[ "$(grep -c "$cr\$" thermostat.uvprojx)" -eq "$(wc -l < thermostat.uvprojx)" ]' "Windows line ends stay Windows line ends"
cp thermostat.uvprojx keil1; "$HX" keil >/dev/null 2>&1; check 'cmp -s keil1 thermostat.uvprojx' "exporting again with nothing changed changes nothing"
out=$("$HX" keil -o keil/thermo.uvprojx 2>&1); check '[ $? -eq 0 ] && grep -q "<FilePath>..\\\\src\\\\thermo.c</FilePath>" keil/thermo.uvprojx' "-o elsewhere: paths relative to it: $out"
cd "$C_DIR"

# ---- several programs from one project: targets with names of their own -----------------
P=$T/programs; mkdir -p $P/src && cd $P
cat > uml.hxproj <<'EOT'
name    = uml
exclude = src/gui.c
[target editor]
exclude = !src/gui.c
[target cli]
name    = uml-cli
defines = NO_GUI
[target core]
name    = umlcore
kind    = lib
exclude = src/main.c
EOT
printf 'int engine(void) { return 4; }\n' > src/engine.c
printf 'int gui(void) { return 1; }\n' > src/gui.c
printf '#include <stdio.h>\nint engine(void);\nint gui(void);\nint main(void) {\n#ifdef NO_GUI\n    printf("cli %%d\\n", engine());\n#else\n    printf("editor %%d\\n", engine() + gui());\n#endif\n    return 0;\n}\n' > src/main.c
out=$("$HX" targets 2>&1); check 'echo "$out" | grep -q "^target   editor  (the default)" && echo "$out" | grep -q "^target   cli -> uml-cli$" && echo "$out" | grep -q "^target   core -> libumlcore.a$"' "targets shows what each builds: $out"
out=$("$HX" build release --all-targets 2>&1); check '[ $? -eq 0 ] && [ "$(dist/editor/release/uml)" = "editor 5" ] && [ "$(dist/cli/release/uml-cli)" = "cli 4" ] && [ -f dist/core/release/libumlcore.a ]' "a target's name = names its program: $out"
check 'echo "$out" | grep -q "^3 of 3 targets built$"' "an all-targets build ends with how it went: $out"
printf 'int gui(void) { return }\n' > src/gui.c
out=$("$HX" build --all-targets 2>&1); check '[ $? -eq 1 ] && echo "$out" | grep -q "^2 of 3 targets built; not: editor$"' "... and names the targets that failed: $out"
printf '[target bad]\nname = a/b\n' >> uml.hxproj
out=$("$HX" targets 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "uml.hxproj:13: .a/b. can.t name a program"' "a program's name can't be a path: $out"
cd "$C_DIR"

# ---- packages: hxide dist ---------------------------------------------------------------------------
cd $P && printf 'int gui(void) { return 1; }\n' > src/gui.c && sed -i '/^\[target bad\]/,$d' uml.hxproj
mkdir -p fonts docs && printf 'font' > fonts/a.ttf && printf 'one\ntwo\r\n' > docs/README-linux.txt && cp docs/README-linux.txt docs/README-windows.txt
cat >> uml.hxproj <<'EOT'

[package linux]
targets = editor cli
files   = fonts docs/README-linux.txt -> README.txt
folder  = uml-linux-x86_64

[package src]
files   = src
archive = none
EOT
out=$("$HX" targets 2>&1); check 'echo "$out" | grep -q "^package  linux: uml-linux-x86_64 (editor, cli)$" && echo "$out" | grep -q "^package  src: uml-src$"' "targets lists the packages: $out"
out=$("$HX" dist --package linux 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^package linux: dist/packages/uml-linux-x86_64/ (4 files, .*) and dist/packages/uml-linux-x86_64.tar.gz"' "dist makes a package's folder and archive: $out"
check '[ "$(dist/packages/uml-linux-x86_64/uml)" = "editor 5" ] && [ "$(dist/packages/uml-linux-x86_64/uml-cli)" = "cli 4" ] && [ -f dist/editor/release/uml ] && [ ! -d dist/editor/debug ]' "its programs, built in release"
check 'file dist/packages/uml-linux-x86_64/uml | grep -q ", stripped" && echo "$out" | grep -q "^cli: uml-cli (stripped)"' "and stripped: $(file dist/packages/uml-linux-x86_64/uml)"
check '[ -f dist/packages/uml-linux-x86_64/fonts/a.ttf ] && [ "$(cat dist/packages/uml-linux-x86_64/README.txt)" = "$(cat docs/README-linux.txt)" ]' "a folder copied whole, a file under a new name"
check '[ "$(tar tzf dist/packages/uml-linux-x86_64.tar.gz | LC_ALL=C sort | tr "\n" " ")" = "uml-linux-x86_64/ uml-linux-x86_64/README.txt uml-linux-x86_64/fonts/ uml-linux-x86_64/fonts/a.ttf uml-linux-x86_64/uml uml-linux-x86_64/uml-cli " ]' "the archive holds the folder: $(tar tzf dist/packages/uml-linux-x86_64.tar.gz | tr '\n' ' ')"
out=$("$HX" dist 2>&1); check '[ $? -eq 0 ] && [ -f dist/packages/uml-src/src/main.c ] && [ ! -e dist/packages/uml-src.tar.gz ] && echo "$out" | grep -q "^2 of 2 packages made$"' "archive = none, and every package in turn: $out"
if command -v x86_64-w64-mingw32-gcc >/dev/null && command -v zip >/dev/null; then
    cat >> uml.hxproj <<'EOT'
[target win]
cc      = x86_64-w64-mingw32-gcc
defines = NO_GUI
ldflags = -static
[package windows]
targets = win
files   = fonts docs/README-windows.txt -> README.txt
crlf    = *.txt
EOT
    out=$("$HX" dist --package windows 2>&1); check '[ $? -eq 0 ] && [ -f dist/packages/uml-windows.zip ] && unzip -l dist/packages/uml-windows.zip | grep -q "uml-windows/uml.exe"' "a Windows build makes a .zip: $out"
    check 'file dist/packages/uml-windows/uml.exe | grep -q "PE32+.*stripped" || x86_64-w64-mingw32-objdump -h dist/packages/uml-windows/uml.exe | grep -qv debug_info' "stripped by MinGW's strip: $(file dist/packages/uml-windows/uml.exe)"
    check '[ "$(od -An -c dist/packages/uml-windows/README.txt | tr -s " ")" = " o n e \r \n t w o \r \n" ]' "crlf = gives Windows line ends, once: $(od -An -c dist/packages/uml-windows/README.txt)"
else
    echo "run.sh: no MinGW-w64 or zip, so the Windows package is skipped"
fi
printf '[package clash]\ntargets = editor editor\n' >> uml.hxproj
out=$("$HX" dist --package clash 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "editor and editor both build uml; give one a name = of its own"' "two programs of one name in a package: $out"
out=$("$HX" dist --package nope 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "no \[package nope\] (it has linux, src"' "an unknown package is named, with the ones there are: $out"
printf '[package lost]\ntargets = cli\nfiles = nowhere.txt\n' >> uml.hxproj
out=$("$HX" dist --package lost 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "\[package lost\]: nowhere.txt isn.t there"' "a missing file is named: $out"
printf '[package bad]\ncolour = red\n' >> uml.hxproj
out=$("$HX" targets 2>&1); check '[ $? -eq 2 ] && echo "$out" | grep -q "a package takes targets, files, folder, archive, crlf and strip, not .colour."' "a package's unknown key: $out"
cd "$C_DIR"

# ---- symbols: hxide's own index ---------------------------------------------------------
S_DIR=$(mktemp -d)
mkdir -p "$S_DIR/src" "$S_DIR/inc"
printf 'name = sx\nincdir = inc\n' > "$S_DIR/sx.hxproj"
printf '#define LIMIT 4\nint twice(int x);\n' > "$S_DIR/inc/api.h"
printf '#include "api.h"\nstatic int hidden = 1;\nint twice(int x) { return 2 * x + hidden; }\nint main(void) { return twice(LIMIT); }\n' > "$S_DIR/src/main.c"
out=$("$HX" -p "$S_DIR" symbols twice 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^inc/api.h:2:5: function decl twice" && echo "$out" | grep -q "^src/main.c:3:5: function def twice"' "symbols finds a declaration in an incdir and the definition: $out"
out=$("$HX" -p "$S_DIR" symbols 2>/dev/null); check 'echo "$out" | grep -q "macro def LIMIT" && echo "$out" | grep -q "variable def hidden" && ! echo "$out" | grep -q " x$"' "every symbol, and no parameters: $out"
out=$("$HX" -p "$S_DIR" symbols nothing_here 2>&1); check '[ $? -eq 1 ] && echo "$out" | grep -q "0 symbols"' "an unknown name exits 1: $out"
rm -rf "$S_DIR"

# ---- import cubemx: STM32CubeMX's CMake project as a project file ----------------------------
P=$T/h745; "$REPO/tests/cubemx/make-tree.sh" $P dual && cd $P
out=$("$HX" import cubemx 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^wrote .*/h745.hxproj: cm7, cm4 (clang)$"' "import cubemx: a target per core, the main one first: $out"
out=$("$HX" targets 2>&1); check 'echo "$out" | grep -q "^target   cm7 -> h745_CM7.elf  (the default)" && echo "$out" | grep -q "^target   cm4 -> h745_CM4.elf"' "each core's program is its .elf: $out"
out=$("$HX" files -t cm7 2>&1); check 'echo "$out" | grep -q "^src      CM7/Core/Src/main.c" && ! echo "$out" | grep -q "CM4/" && echo "$out" | grep -q "^src      Common/Src/system_stm32h7xx_dualcore_boot_cm4_cm7.c" && echo "$out" | grep -q "^excluded Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_sai.c" && echo "$out" | grep -q "^excluded Drivers/CMSIS/DSP/"' "cm7 builds its own folder, the shared ones, and none of what CubeMX doesn't use: $out"
check 'grep -q "^cflags  = .*-mcpu=cortex-m4 -mfpu=fpv4-sp-d16" h745.hxproj && grep -q "^defines = CORE_CM4 " h745.hxproj && grep -q "^ldflags = .*-T CM4/STM32H745ZITX_FLASH.ld" h745.hxproj' "the M4's own flags, define and linker script"
printf 'int mine;\n' > CM7/Core/Src/mine.c
out=$("$HX" files -t cm7 2>&1); check 'echo "$out" | grep -q "^src      CM7/Core/Src/mine.c"' "a file added to a core's folder builds with no import: $out"
sed -i 's/^\[target cm7\]$/[target cm7]\ndefines = MGOS_VM=1/' h745.hxproj
sed -i 's|^\(    ${CMAKE_CURRENT_SOURCE_DIR}/../../../Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_gpio.c\)$|\1\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../../Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_sai.c|' CM7/cmake/stm32cubemx/CMakeLists.txt
out=$("$HX" import cubemx 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "^updated " && grep -q "^defines = MGOS_VM=1$" h745.hxproj' "importing again keeps a line of your own: $out"
out=$("$HX" files -t cm7 2>&1); check 'echo "$out" | grep -q "^src      Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_sai.c" && echo "$out" | grep -q "^src      CM7/Core/Src/mine.c"' "... and takes CubeMX's change (a HAL module now used), still building your file: $out"
out=$("$HX" files -t cm4 2>&1); check 'echo "$out" | grep -q "^excluded Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_sai.c"' "... for that core only: $out"
cp h745.hxproj h745.before; "$HX" import cubemx >/dev/null 2>&1; check 'cmp -s h745.before h745.hxproj' "importing with nothing changed changes nothing"
rm -f h745.before CM7/Core/Src/mine.c
if command -v arm-none-eabi-gcc >/dev/null && command -v arm-none-eabi-readelf >/dev/null; then
    out=$("$HX" import cubemx --gcc 2>&1 && "$HX" build -t cm7 2>&1 && "$HX" build release -t cm4 2>&1)
    check '[ $? -eq 0 ] && arm-none-eabi-readelf -A dist/cm7/debug/h745_CM7.elf | grep -q "Tag_FP_arch: FPv5/FP-D16" && arm-none-eabi-readelf -A dist/cm4/release/h745_CM4.elf | grep -q "Tag_FP_arch: VFPv4-D16"' "--gcc: both cores built by arm-none-eabi-gcc, each for its own FPU: $out"
else
    echo "skip: import cubemx --gcc builds (no arm-none-eabi-gcc)"
fi
P=$T/h743; "$REPO/tests/cubemx/make-tree.sh" $P single && cd $P
out=$("$HX" import cubemx 2>&1); check '[ $? -eq 0 ] && echo "$out" | grep -q "h743.hxproj: cm7 (clang)" && ! grep -q "^folder" h743.hxproj && grep -q "^exclude = Drivers/CMSIS/ " h743.hxproj' "a single core with its startup file at the top: the whole folder, narrowed: $out"
mkdir -p $T/notcubemx && cd $T/notcubemx && printf 'int x;\n' > a.c
out=$("$HX" import cubemx 2>&1); check '[ $? -ne 0 ] && echo "$out" | grep -q "Toolchain/IDE: CMake"' "a folder that isn't a CubeMX CMake project says how to make one: $out"
cd $T/hello

# ---- no compiler -----------------------------------------------------------------------
out=$(HXIDE_CC=no-such-cc "$HX" build 2>&1); check '[ $? -ne 0 ] && echo "$out" | grep -q "can.t find the C compiler .no-such-cc."' "a missing compiler is named: $out"

echo "run.sh: $pass passed, $fail failed ($HXIDE_CC)"
[ $fail -eq 0 ]
