# Porting a Makefile project to hxide

This is for moving a C project built by a Makefile (hxui programs, hx libraries, hxci tests, MinGW builds, `make dist`) to a `NAME.hxproj` that hxide builds, tests, debugs and packages. Each Makefile pattern below has the project-file lines that replace it. A worked example comes after the patterns: nukesolitaire, ported and checked against its own `make test` and `make dist`.

When you port a project, keep the Makefile until the checks at the end pass, then delete it.

## The steps

1. In the project's folder, run `hxide init NAME`, or write `NAME.hxproj` by hand from the patterns below.
2. Run `hxide files -t TARGET` for each target. It lists what each target builds, so you can compare it with the Makefile's source lists.
3. Run `hxide build release --all-targets`. Each program lands in `dist/<target>/release/`.
4. Run `hxide test CONFIG --all-targets`. Compare the counts with the Makefile's test run.
5. Run `hxide dist`. Compare `dist/packages/*` with what `make dist` made: the file list, the modes, and a run of each program.
6. Delete the Makefile and anything that existed only for it, such as `hxci.toml` if hxide runs the tests now. Add `build/`, `dist/`, `.hxide/` (the window's breakpoints and choices) and `.cache/` (clangd's) to `.gitignore`. A `make shots`-style goal becomes a script in `tools/` (see "Other goals"), and the README's `make` lines become `hxide` ones.

**When the Makefile has to stay** (hxuml's GitHub CI runs it on Linux and macOS and publishes releases with it), add the project file beside it and keep both. hxide can't run in CI until it's on GitHub, and it doesn't build for macOS. Say in the README which one does what, and in AGENTS.md how to keep their source lists in step.

**A project that keeps files of its own in `dist/`** (hxuml's `dist/README-*.txt`): hxide's builds go in `dist/<target>/` and `dist/packages/`, so add `/dist/*/` to `.gitignore`. `hxide clean` removes only those folders, not the project's own files.

## Patterns

### Sibling checkouts (`HXUI ?= ../hxui`)

```make
INC  := -Isrc -I$(HXUI)/include -I$(HXUI)/src
CORE := $(HXUI)/src/hxu_core.c $(HXUI)/src/hxu_record.c ...
```

```ini
incdir = src ../hxui/include ../hxui/src ../hxci/include
source = ../hxui/src/hxu_core.c ../hxui/src/hxu_record.c ../hxui/src/hxu_text.c ../hxui/src/hxu_path.c
```

- **`source =`** names single files from outside the folder. Their objects go to `build/obj/<target>/<config>/ext/`, so the sibling checkout stays clean.
- **`folder = ../lib`** instead brings a whole folder in, shown in the project tree. Use it for a library you're also editing, and `source =` for the few files you take from one.
- **No `HXUI=` override:** the path is in the file. To build against another checkout, edit the line or put a link at `../hxui`.

### A platform file per target (`X11`, `KMS`, `WINP`, `out/hxm_out_*.c`)

Each `make` goal that swaps the platform becomes a target. Lists in a target add to the top of the file, so the shared part is written once:

```ini
source = ../hxmix/src/hxmix.c ../hxui/src/hxu_audio.c          # every target

[target linux]
source = ../hxui/src/plat_x11.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_alsa.c
libs   = dl pthread

[target kms]
name   = nuke_kms                                               # its own program name
source = ../hxui/src/plat_kms.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_alsa.c
libs   = dl pthread
```

- **Different output names** (`nuke`, `nuke_kms`, `hxuml-cli`): give a target `name =`. Otherwise every target's program takes the project's name, which clashes when two of them go into one package.
- **`-DSOMETHING` for one build** (`-DHXUML_NO_GUI`): put `defines = SOMETHING` in that target. If the code isn't needed there, add `exclude = src/gui/**` too.
- **Several programs from one folder** (a library and its `examples/demo.c`): a target with its own `main = examples/demo.c`, or `exclude =` lines for the other `main`s.

### MinGW (`WIN_CC ?= x86_64-w64-mingw32-gcc`, `make win`)

```ini
[target windows]
cc      = x86_64-w64-mingw32-gcc       # the target's compiler wins over HXIDE_CC
source  = ../hxui/src/plat_win32.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_wasapi.c
libs    = ole32 gdi32 user32
ldflags = -static -mwindows            # -mwindows: no console window
exclude = tests/
```

- **The program** is `NAME.exe`.
- **Tests:** a Windows target's own tests run under wine, if wine is installed.
- **`WIN_CC=gcc` under MSYS2** has no equivalent: hxide runs on Linux.

### hxci tests (`run_tests_*`, `hxci.toml`)

```make
$(T)/run_tests_rules: tests/rules.c $(RULES)
$(T)/run_tests_ui:    tests/ui.c $(GAME) $(CORE) $(HXUI)/src/plat_null.c ...
```

Each test file with `HXTESTS_MAIN()` becomes its own program, `run_tests_<file>`. hxide runs all of them as one set, so dependencies between suites still work. Add hxtests.h's folder to `incdir =`.

- **Test programs that differ only in their test file** (hxds: one per module): nothing more to write. Each is linked with the project's sources, so `tests/dlist.c` becomes `run_tests_dlist`.
- **Test programs that need different sources** (a `ui` test on hxui's null platform, a `gpu` test on X11): put each in a target with those sources. Use `exclude =` to keep the other tests out. `hxide test --all-targets` builds every target's test programs and runs them all as one set, so `gpu` can still depend on `ui/surfaces_are_built`. A target with no test files is skipped, not built.
- **A target that's only for tests:** `kind = lib`, so it needs no `main`. Exclude the program's `main.c` from it.
- **Suite names:** with one test file per target, the program is `run_tests_<project>`, so name the suite in the file: `#define HXTESTS_SUITE "ui"`. That's needed when tests depend on each other across targets.
- **`ASAN_OPTIONS=detect_leaks=0 hxci run`:** use `env = ASAN_OPTIONS=detect_leaks=0`. It's set for every test, and for the program when you debug it.
- **What hxci does that hxide doesn't:** `hxci run --affected`, its result cache, and running tests in parallel. `hxci run` still works on the programs hxide builds (`build/<target>/<config>/run_tests_*`) if you keep an `hxci.toml` with that glob.

### Plain test programs (`$(B)/basic`, `$(B)/exact 1 3000000`)

Tests that are programs of their own, with a `main()` and an exit code, become hxci tests. That's how hxmix's were ported:

- **Functions:** each test function becomes an `HXTEST(name)`, and `main` becomes `HXTESTS_MAIN()`. Name the suite with `#define HXTESTS_SUITE "basic"` before the include.
- **A `CHECK(cond, fmt, ...)` with a message:** keep the message by recording the check with hxci and the message as a note:

  ```c
  #define CHECK(c, ...) do { int ok_ = (c) ? 1 : 0; if (!ok_) hxtests_note(__VA_ARGS__); \
                             HXTESTS_CHECK_(hxtests_check_(0, ok_, #c, __FILE__, __LINE__)); } while (0)
  ```

  Each condition is evaluated once, so a check with side effects (`CHECK(open(...) == -1, ...)`) still works.
- **Arguments** (`exact 1 3000000`, run three times): a test for each run, `HXTEST(seed_1, .timeout_ms = 600000) { HXCHECK(run(1, 3000000) == 0); }`. Each test runs in a process of its own, so global state starts fresh, as it did for each run of the program.
- **Optional inputs** (files to check, a file to compare with): an environment variable the test reads (`HXMIX_WAVS`). With it unset, the test passes with a note.
- **A mode that writes a file** (`--dump`): a test with `.outputs = 1` that writes it into `hxtests_dir()`.
- **Printed results** (`seed 1: ... bit-exact`): `hxtests_note()`. Notes go into the test's events.
- **A file that needs other flags** (hxmix's model is GNU C, built with `-w`): a target of its own, with `std.c = gnu11` and `cflags = -w`. `hxide test --all-targets` runs it with the rest.

### Sanitized tests (`SAN := -O1 -g -fsanitize=address,undefined`)

```ini
[config san]
cflags  = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
ldflags = -fsanitize=address,undefined
```

Then run `hxide test san --all-targets`, or pick `san` in the window's configuration dropdown and press Ctrl+T.

- **Why not `[debug]`:** MinGW can't build with sanitizers, and a config applies to every target, so `hxide build --all-targets` in debug would fail on the Windows target. A config of its own keeps debug buildable everywhere. `test --all-targets` skips targets with no tests, so the Windows target is never built in `san`.
- **`make tsan`:** another config, `[config tsan]` with `-fsanitize=thread`. A test that needs it alone (hxds's `spsc_ring_stress`) can go in a target of its own.

### Release flags (`CFLAGS ?= -O2`)

hxide's `release` is `-O2 -DNDEBUG`. If the Makefile's release build kept `assert()`s working, say so:

```ini
[release]
cflags = -O2
```

**Per-file flags** (hxds builds `spsc_ring.c` as C11 and the rest as C99) don't exist: put the files that need other flags in a target of their own. hxds's `lib` target is C99 and excludes the ring and its tests, and its `spsc` target is C11 and takes only those:

```ini
std.c   = c99

[target lib]
exclude = src/hxds_spsc_ring.c tests/spsc_ring.c tests/spsc_ring_stress.c

[target spsc]
name    = hxds-spsc
std.c   = c11
exclude = src/ tests/ !src/hxds_spsc_ring.c !tests/spsc_ring.c !tests/spsc_ring_stress.c
```

In `exclude =`, the last pattern that matches wins, and a target's patterns come after the top section's.

### `make dist`

```make
dist-linux:
	$(CC) ... -O2 -s ... -o $(LINUX)/nuke
	cp $(EXTRAS) $(LINUX)/
	tar -C $(DIST) -czf $(LINUX).tar.gz $(notdir $(LINUX))
dist-windows:
	...
	sed 's/$$/\r/' packaging/README.txt > $(WINDOWS)/README.txt
	cd $(DIST) && zip -qr ...
```

```ini
[package linux]
targets = linux kms                       # built in release, stripped (no -s needed)
files   = fonts/DejaVuSansMono-Bold.ttf fonts/LICENSE-DejaVu.txt packaging/README.txt
folder  = nuke-solitaire-linux-x86_64

[package windows]
targets = windows                         # stripped with x86_64-w64-mingw32-strip
files   = fonts/DejaVuSansMono-Bold.ttf fonts/LICENSE-DejaVu.txt packaging/README.txt
crlf    = README.txt                      # the sed 's/$/\r/'
folder  = nuke-solitaire-windows-x86_64
```

- **Different READMEs per platform** (hxuml's `dist/README-linux.txt`): `files = dist/README-linux.txt -> README.txt`.
- **Whole folders** (`cp -r fonts docs examples`): name the folder.
- **Where it goes:** `dist/packages/<folder>/` and `.tar.gz`/`.zip`, not `dist/` or `build/dist/`. hxide keeps `dist/<target>/` for the plain builds.
- **A Mac package** (hxuml's `dist-macos`) isn't covered: hxide makes Linux and Windows builds.

### Other goals (`make shots`, `make test-gui`, `make examples`, `make size`)

hxide has no custom commands. Keep these as a small script beside the project (`tools/shots.sh`) that runs the programs hxide built, from `dist/<target>/<config>/`. A GUI test that needs a display can be an hxci test in a target with the X11 platform, as nukesolitaire's `gpu` tests are.

## Worked example: nukesolitaire

Its Makefile has these goals:
- **Programs:** `nuke` (X11 and ALSA), `nuke_kms`, `nuke.exe` (MinGW).
- **Tests:** three hxci test programs with different platforms: `rules`, `ui` (hxui's null platform) and `gpu` (X11), sanitized, with `ASAN_OPTIONS=detect_leaks=0`.
- **Packages:** `make dist`, a Linux folder and `.tar.gz`, and a Windows folder and `.zip`.

This is the whole `nuke.hxproj`:

```ini
name    = nuke
std.c   = c11
cflags  = -Wall -Wextra -Wshadow
incdir  = src ../hxui/include ../hxui/src ../hxmix/include ../hxci/include
libs    = m
env     = ASAN_OPTIONS=detect_leaks=0

# hxui's core and the mixer; each target adds its platform and audio output
source  = ../hxui/src/hxu_core.c ../hxui/src/hxu_record.c ../hxui/src/hxu_text.c ../hxui/src/hxu_path.c
source  = ../hxmix/src/hxmix.c ../hxmix/src/hxm_wav.c ../hxui/src/hxu_audio.c

[release]
cflags  = -O2

[config san]                    # what the tests run under: hxide test san --all-targets
cflags  = -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
ldflags = -fsanitize=address,undefined

[target linux]                  # the game on X11 with ALSA, and the GPU test
source  = ../hxui/src/plat_x11.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_alsa.c
libs    = dl pthread
exclude = tests/rules.c tests/ui.c

[target headless]               # hxui's null platform: the rules and UI tests, no window
name    = nuke-headless
kind    = lib
source  = ../hxui/src/plat_null.c ../hxmix/out/hxm_out_null.c
libs    = pthread
exclude = src/main.c tests/gpu.c

[target kms]                    # full screen on DRM/KMS, from a console
name    = nuke_kms
source  = ../hxui/src/plat_kms.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_alsa.c
libs    = dl pthread
exclude = tests/

[target windows]                # cross-compiled with MinGW-w64
cc      = x86_64-w64-mingw32-gcc
source  = ../hxui/src/plat_win32.c ../hxui/src/gfx_gles2.c ../hxmix/out/hxm_out_wasapi.c
libs    = ole32 gdi32 user32
ldflags = -static -mwindows
exclude = tests/

[package linux]
targets = linux kms
files   = fonts/DejaVuSansMono-Bold.ttf fonts/LICENSE-DejaVu.txt packaging/README.txt
folder  = nuke-solitaire-linux-x86_64

[package windows]
targets = windows
files   = fonts/DejaVuSansMono-Bold.ttf fonts/LICENSE-DejaVu.txt packaging/README.txt
crlf    = README.txt
folder  = nuke-solitaire-windows-x86_64
```

These checks were run on a copy of nukesolitaire beside the real hxui, hxmix and hxci:

| Check | `make` | hxide |
|---|---|---|
| Tests, sanitized, under xvfb | `make test`: 29 passed, 1 failed | `hxide test san --all-targets`: 29 passed, 1 failed, the same test |
| The Linux package | `nuke`, `nuke_kms`, the font, its licence, `README.txt` | the same files, with the same modes |
| The Windows package | `nuke.exe` 242176 bytes, `README.txt` with CRLF | `nuke.exe` 242176 bytes, `README.txt` byte for byte the same |
| The game's first screen | `nuke --shot` | the same picture, pixel for pixel |

- **The failing test** is `gpu/a_missile_glows_where_war_puts_it`. Under xvfb's software renderer it finds 1 of 5 missiles lit. It fails the same way under `make`, so it's the test and xvfb, not the port.
- **The Linux programs differ by about 500 bytes,** because make's `cc` is gcc and hxide's default is clang. Add `cc = gcc` to the top of the file to match.
