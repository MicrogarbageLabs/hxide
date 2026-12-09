# hxide

A small IDE and debugger for C, C++ and Rust on Linux, drawn with [hxui](../hxui) on the GPU.

The plan:
- **A project is a folder.** The root is the directory the project file is in. Every source file under it is built unless it's marked excluded, so there's no file list to maintain.
- **Clang builds**, debug and release. Objects go to `build/`, and what you ship goes to `dist/`, so the source tree stays clean.
- **A debugger that shows the whole stack:** line stepping, breakpoints, watches, and a deep call stack where each frame expands to its locals. A pointer passed down shows the caller's variable changing too. It will speak the Debug Adapter Protocol through `lldb-dap`, so it reads the DWARF that clang and rustc produce. The same protocol later reaches microcontrollers over SWD through `probe-rs`, starting with the RP2040.
- **A lean editor:** a file tree, project-wide search, and unit-test results in the IDE.
- **Everything from the command line too**, so CI runs exactly what the IDE runs.

## Status

**Milestone 1, the build and test command line, works.** The editor, debugger and file tree come next (see the roadmap below).

## Building hxide

```sh
sudo apt install clang lld lldb     # clang to build projects; lldb-dap later, for debugging
make                                # bootstraps build/boot/hxide with the system's cc
build/boot/hxide build              # from then on hxide builds itself (dist/debug/hxide)
make test                           # its unit tests, then the end-to-end checks
```

Without clang installed, `HXIDE_CC=gcc HXIDE_CXX=g++` builds the same way.

## Use

```sh
hxide init hello            # writes hello.hxproj in this directory
hxide build                 # debug: dist/debug/hello
hxide build release         # dist/release/hello
hxide test --junit out.xml  # build, run the unit tests, exit 1 if any failed
hxide files                 # what's built, what's a test, what's excluded
hxide clean [release]
```

`-j N` sets the number of compiles at once (default: one per CPU), and `-v` prints each command. `-p PATH` picks the project file. Otherwise hxide looks in the current directory and then the ones above it.

## The project file

```ini
# hello.hxproj -- every C/C++ file under this directory is built, except what `exclude` names.
name    = hello
kind    = exe              # exe | lib (static) | shared
main    = src/main.c       # left out of the test binary (found by itself if there's one main())
std.c   = c17
std.cxx = c++20
incdir  = include
cflags  = -Wall -Wextra    # C and C++
cxxflags = -fno-exceptions # C++ only
libs    = m pthread
exclude = third_party/**   # gitignore-style; later lines win
exclude = !third_party/keep.c
test    = tests/**         # test-only sources (default: tests/ and test/)

[debug]                    # added on top for this config (default -O0 -g3)
cflags  = -O0 -g3 -fsanitize=address
ldflags = -fsanitize=address

[release]                  # default -O2 -DNDEBUG
cflags  = -O2 -DNDEBUG
```

- **Sources** are `.c`, `.cc`, `.cpp`, `.cxx`, `.c++`, `.s` and `.S` files. `build/`, `dist/` and hidden directories are never sources.
- **Patterns** work like `.gitignore`. A name with no slash matches at any depth. A slash anchors it to the root, and a trailing slash matches directories only. `*` stays within a folder and `**` crosses folders. `!` brings back something an earlier line excluded.
- **Compilers** are `clang` and `clang++` unless `cc =`/`cxx =` in the file or `HXIDE_CC`/`HXIDE_CXX` say otherwise. C++ objects link with the C++ compiler.
- **Errors** in the file name the line, and unknown keys are errors.

## What goes where

```
build/obj/<config>/<source path>.o   objects, with .d (headers read), .cmd (the command) and .log (its output)
build/<config>/<name>-tests          the test binary
build/<config>/test-results.jsonl    the last run's results
build/compile_commands.json          for clangd and the editor
dist/<config>/<name>                 the program, lib<name>.a or lib<name>.so
```

An object is rebuilt when its source or a header it read is newer, or when its command changed (flags, compiler or config). Compiles run in parallel, and each one's output is printed whole when it finishes, so messages don't interleave.

## Unit tests

```c
#include "hxtest.h"
TEST(adds) {
    CHECK(add(2, 2) == 4);             /* keeps going */
    CHECK_EQ(add(2, 3), 5);            /* shows both values */
    CHECK_STR(name(), "hxide");
    CHECK_NEAR(ratio(), 0.5, 1e-9);
    REQUIRE(p != NULL);                /* stops this test */
    if (no_gpu()) SKIP("no GPU");
}
```

- **What's built:** `hxide test` builds the test sources with everything except `main()`, plus a runner made from `include/hxtest.h`.
- **Isolation:** each test runs in its own process, so a crash fails just that test, and so does a hang after `HXTEST_TIMEOUT` seconds (60).
- **Results:** printed as they happen, summarised with where each failure was, and written as JUnit XML with `--junit`, which GitHub, GitLab and Jenkins all read.
- **Exit code:** 1 if anything failed or crashed.
- **Running it directly:** `build/debug/NAME-tests [filter]` works on its own too.

## In CI

```yaml
- run: sudo apt-get install -y clang
- run: make && build/boot/hxide build release && build/boot/hxide test --junit results.xml
```

## Tests

| | What |
|---|---|
| `tests/proj_test.c` (7 tests, `hxide test`) | glob and gitignore matching, word splitting with quotes, loading a project and sorting its files into source, test and excluded, finding it from a subdirectory, and error messages with line numbers |
| `tests/run.sh` (33 checks) | throwaway projects. Building and running a program; doing nothing when nothing changed; a header change rebuilding only its user; changed flags rebuilding everything; release apart from debug; a compile error with its location, then the fix; excluding and bringing back files; C and C++ in one program; static and shared libraries; tests that pass, fail, crash, hang, skip and stop on REQUIRE, with their JUnit XML and a filter; clean; a missing compiler |

## Roadmap

1. ~~**Build and test from the command line**~~ (this).
2. **The window:** an hxui shell with a file tree that marks files included or excluded (it writes the same `exclude` lines), the build output pane with clickable errors, and a read-only code view that draws only the visible lines.
3. **Editing:** a piece table, tree-sitter highlighting, project-wide search and replace, clangd for completion (`compile_commands.json` is already written).
4. **Debugging** through `lldb-dap`: breakpoints, stepping, the call stack with each frame's locals expanding on demand, watches.
5. **Rust:** `cargo` builds, and the same debugger.
6. **Microcontrollers:** RP2040 over SWD through `probe-rs`'s DAP server, then more targets.
