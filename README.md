# hxide

A small IDE and debugger for C, C++ and Rust on Linux and Windows, drawn with [hxui](https://github.com/MicrogarbageLabs/hxui) on the GPU.

**Download:** the [releases](https://github.com/MicrogarbageLabs/hxide/releases) have a folder for Linux and one for Windows, each with its own clang, lld, lldb-dap and clangd, so nothing else needs installing. The [nightly](https://github.com/MicrogarbageLabs/hxide/releases/tag/nightly) is the latest `main`, built every night it changes.

![hxide with the thermostat example open: the project tree, main.c with clangd ready, and a build in the output pane](docs/screenshots/editor.png)

| Tests | Debugging |
|---|---|
| ![The thermostat's seven hxci tests passing in the output pane](docs/screenshots/tests.png) | ![Stopped at a breakpoint in thermo_tick, with watches and the call stack's frames and locals](docs/screenshots/debug.png) |
| Each test runs in its own process, and the results show in the output pane. | Stopped at a breakpoint: watches, and a call stack whose frames open to their locals. |

The screenshots are of [examples/thermostat](examples/thermostat/), on Linux.

The plan:
- **A project is a folder.** The root is the directory the project file is in. Every source file under it is built unless it's marked excluded, so there's no file list to maintain. A Rust project is just its `Cargo.toml`.
- **Clang builds**, debug and release. Objects go to `build/`, and what you ship goes to `dist/`, so the source tree stays clean.
- **A debugger that shows the whole stack:** line stepping, breakpoints, watches, and a deep call stack where each frame expands to its locals. A pointer passed down shows the caller's variable changing too. It speaks the Debug Adapter Protocol through `lldb-dap`, so it reads the DWARF that clang and rustc produce. The same protocol later reaches microcontrollers over SWD through `probe-rs`, starting with the RP2040.
- **A lean editor:** a file tree, project-wide search, and unit-test results in the IDE.
- **Everything from the command line too**, so CI runs exactly what the IDE runs.

## Status

**Milestones 1, 2, 4 and 5 work, and most of 3.** The build and test command line works, for C, C++ and Rust. So does the window: a file tree with include boxes, an editor with C/C++ and Rust colours, clangd and rust-analyzer completion, find and replace in a file or across the project, going to definitions with or without clangd, build and test output with clickable errors, and a debugger. Microcontrollers come next (see the roadmap below).

## The window

```sh
hxide                 # or: hxide ide [release] [--open src/main.c:40] [--project ../client]
```

- **Projects in tabs:** a row of tabs under the menu bar, one per open project, each with its own files, build, clangd, debugger, output and debug pane. They all keep going in background tabs, so a server and its client (two separate projects) can be debugged at the same time. Keys and the toolbar act on the tab shown, and switching shows that project's files, call stack, watches and stopped line.
  - **The dot on a tab:** green while its program runs, yellow while it's stopped, blue while it builds, and grey once it has exited. A project that stops in the background gets a brighter dot, and the status bar says so ("client: stopped at breakpoint, net.c:88"). Switching to it shows where.
  - **Opening and closing:** the + after the tabs, or File > Open Project (Ctrl+Shift+O), takes a .hxproj file or a folder with one in it, and `hxide ide --project PATH` opens more at the start. A folder with no project file gets one if you press Enter a second time: `FOLDER.hxproj`, building every C/C++ file in it, as `hxide init` writes. A Cargo.toml, or a folder with one, opens a Rust project. The x on a tab, middle-click, or File > Close Project closes it; unsaved files warn once. Ctrl+Shift+PageDown and Ctrl+Shift+PageUp move between projects.
  - **One window per project:** a project open in two hxide windows would share build/, dist/ and its breakpoints, so the second one warns. `.hxide/lock` is held while it's open.
- **Menus and toolbar:** File, Edit, Build and Debug menus (Alt+F, E, B, D, then arrows and Enter), and a toolbar in three groups: new, open, save, save all, close; build, rebuild, clean, test, stop the build, a configuration dropdown, and a target dropdown when the project has targets; then start or continue debugging, pause, stop, and step over, into and out. Buttons that can't do anything now are grayed out (the stepping ones until the program is stopped). Hovering one shows its name and shortcut. The menus, the toolbar and the shortcuts all come from one table of commands, so they always agree.
- **Open File** (Ctrl+O) is a file browser: a path you can type, with the folder it names listed below and narrowed to what starts with what you've typed after the last slash. Folders come first and hidden files show when you type a dot. Up and Down pick, Tab completes, and Enter or a click opens a folder or the file. Backspace past a slash goes up a folder, and Project, Home and / jump. `~` is your home folder. Files outside the project open too.
- **New File** (Ctrl+N) and **New Folder** (Ctrl+Shift+N) use the same browser, starting in the folder of the file you're editing: go to the folder, type the name (any extension), and press Enter. A new file opens straight away.
- **The trash:** Shift+Delete on a row, or the bin that shows when you hover one, asks first, then moves it to the desktop's trash (`~/.local/share/Trash`, as file managers use, so it can be restored from there). A folder goes with everything in it, and nothing is deleted outright. File > Move File to Trash does the same for the file you're editing. Open files inside it are closed, and if one isn't saved, nothing is moved.
- **Tabs:** each open file has a tab above the editor, in the order they were opened. Drag a tab to move it and scroll the row with the wheel. A tab shows the file's name (with its folder when two open files share a name), a dot while it's unsaved, and an x on hover. A yellow arrow means the debugger is stopped in that file. Middle-click or the x closes it, and right-click has Close Others, Close All, and copying the path. Ctrl+Tab and Ctrl+Shift+Tab (or Ctrl+PageDown and Ctrl+PageUp) go to the next and previous tab. Closing the file you're looking at goes back to the one you used before it, and Close All leaves unsaved files open.
- **Scroll bars:** every pane (the editor, the project, the file browser, the output and the debug pane) has one down the side, and one along the bottom when a line is wider than the pane. Drag a bar, or click anywhere along it to jump there. A bar widens when the pointer is over it. Shift+wheel scrolls sideways.
- **Build Options** (Build > Build Options, Alt+F7, or the sliders on the toolbar) shows the project file's build settings as a form, like Keil's Options for Target. Across the top is where a setting goes: the whole project, one target or one configuration. Below are the fields that place takes: the program's name, defines, include folders, C/C++ flags, C++ flags, link flags, libraries, the C and C++ standards and compilers, the kind, the program's arguments and its environment. A target's empty field hints at what the whole project already says there. A dot marks the places you've changed, and below the fields are the compile and link commands in effect. Apply or OK writes only what changed, each into its own section, keeping the file's spacing and comments, then reads the project again. A value the project file refuses (a kind of `foo`) isn't saved, and the window says why. Tab and Up/Down move between fields, Ctrl+PageUp and Ctrl+PageDown between places, Enter is OK and Esc is Cancel.
- **Go to File** (Ctrl+P) narrows the project's files as you type: names that start with what you typed come first, then names and paths that contain it, then paths that have its letters in order. **Close** (Ctrl+W) goes back to the file you had open before; on an unsaved file it warns once.
- **Project explorer and file browser:** the left pane has two parts, with a splitter between them. On top is the project, showing only what it's made of: sources and tests (excluded ones too, struck through, so they can come back), headers, the project file, and the `source =` files from outside the folder in a group at the end. Below is everything on disk, starting at the project folder. The arrow in its header goes up a level, and Browse From Here starts it at any folder. Folders are read when you open them, and again after builds and after anything you do here.
  - **Right-click** (in either part) has Open, New File Here, New Folder Here, Cut, Copy, Paste, Rename, Move to Trash, Copy Path, Copy Relative Path, and Include in or Leave Out of the Build. The browser adds Browse From Here, Show Hidden Files and Read Again. Pasting a copy where the name's taken makes "name copy.c". Cut and paste, or dragging something onto a folder, moves it, even to another drive.
  - **Keys** in the browser: arrows to move and open folders, Enter to open, F2 to rename, Delete for the trash, and Ctrl+C, Ctrl+X and Ctrl+V.
  - **Open files follow** when they, or a folder they're in, are moved or renamed: the tab, clangd and the breakpoints all go with them.
- **File tree:** each source file has a box. Unticking it excludes the file and writes the smallest change to the project file: it removes a line that said the opposite, or adds `exclude = path` (or `exclude = !path` inside an excluded folder). Excluded files are struck through, and test files are pink and tagged `test`. Clicking a file opens it.
- **Editor:** draws only the lines on screen, coloured by a small C/C++ lexer that re-reads only from the first changed line. Click, drag, double-click a word, triple-click or click the gutter for a line, Shift to extend.
  - **Editing:** Enter keeps the indent and opens `{}` onto three lines. Tab and Shift+Tab indent selected lines, using the file's own indent (tabs or 2, 4 or 8 spaces, guessed from the file). Backspace steps back through soft tabs.
  - **Undo:** goes a word at a time, and undoing back to the saved text counts as unmodified.
  - **Open files:** kept in memory while you switch, marked with a dot in the tree, a `*` in the title and "unsaved" in the status bar. A file changed on disk is reloaded if you haven't edited it.
  - **Saving:** Ctrl+S saves (CRLF files stay CRLF, and permissions are kept), and Build and Test save first.
  - **Quitting with unsaved files** warns once, and the second close quits.
- **Output:** builds and tests run in the background as `hxide build`/`hxide test`, the same commands CI uses. Errors are red, warnings yellow, notes grey, and passes green. Clicking a line with a location opens the file there, and F4 or F8 goes to the next error. Warnings from files that didn't need recompiling are shown again, so they stay visible until they're fixed.
- **Find and replace:** Ctrl+F finds in the file as you type, starting from the selection, with every match boxed and "2 of 5" counted. Enter and Shift+Enter (or F3 and Shift+F3) go to the next and previous, and Alt+C and Alt+W match case and whole words. Ctrl+H adds a replace field: Enter replaces one, and Ctrl+Enter replaces all as one undo step.
- **clangd:** found by itself (`clangd`, `clangd-18`, ...) or set with `HXIDE_CLANGD="command args"`, and `none` turns it off. Without it the editor works as before. Its log is `build/clangd.log`, and it reads `build/compile_commands.json`, so build once for it to know your flags.
  - **Completion:** opens as you type a name (from the second letter, not in comments or strings), after `.`, `->` and `::`, or with Ctrl+Space. The list filters as you keep typing, best matches first, and asks clangd again when its list was incomplete. Up and Down choose, Enter or Tab accept, and Esc closes it.
  - **Go to definition:** F12 or Ctrl+click goes there, even into system headers, and Alt+Left goes back. Ctrl+F12 goes to the declaration. When clangd isn't there, or finds nothing, hxide's own index answers (below).
  - **Diagnostics:** clangd's warnings and errors are wavy lines with a dot in the gutter. The message for the caret's line shows in the status bar.
  - **Sync:** edits are sent 300 ms after you stop typing, and straight away before a request.
- **rust-analyzer** does the same for a Rust project: completion, go to definition and diagnostics. It's found in `$PATH` or `~/.cargo/bin` (`rustup component add rust-analyzer rust-src`), or set with `HXIDE_RUST_ANALYZER`, and `none` turns it off. Its log is `build/rust-analyzer.log`, and its own `cargo check` works in `build/rust-analyzer/`, apart from the build's.
- **Debugger:** F5 builds and runs the program under `lldb-dap` (found by itself, or set with `HXIDE_LLDB_DAP`), with `args =` from the project file. Its log is `build/lldb-dap.log`.
  - **Breakpoints:** click the column left of the line numbers, or press F9. They're kept while you edit, moving with their lines, and between runs in `.hxide/session`. While debugging, a hollow circle is one the debugger couldn't place yet.
  - **Stepping:** F5 continues, F10 steps over, F11 steps in, and Shift+F11 steps out. F6 pauses and Shift+F5 stops. The toolbar has the same buttons. The line it's stopped on is yellow with an arrow.
  - **The call stack** fills the pane on the right, every frame down to `_start`. The top frame is open, showing its locals. Open any other frame to see its locals too, and open a pointer or struct to see what's in it. Structs and arrays show a preview such as `{x=5, y=7}`. What you open stays open across steps.
  - **Changed values are orange:** after a step, every value that differs from the last stop is marked, in every open frame. A pointer passed down shows the caller's variable changing.
  - **Clicking a frame** shows its line in green and evaluates the watches there. Stopped inside libc, the first frame with source is chosen.
  - **Watches:** click "+ add a watch", or Shift+F9 for the selection or the name at the caret (`p->next.x` included). The x on a watch removes it, and watches are kept in `.hxide/session`.
  - **Output:** what the program prints goes to the output pane, followed by its exit code.
  - **Rust:** the toolchain's own formatters are loaded, so a `String` shows `"item 0"`, a `Vec` its size and items, and an enum its variant, such as `Circle{r:2}`. With `rust-src` installed, frames inside `std` open its source. lldb 18 lacks two calls the formatters make, so hxide adds them when they're missing.
- **Project search:** Ctrl+Shift+F searches every file in the project, using what's being edited for open files. It searches for the find field's text, or the word at the caret. Results go to the output pane and are clickable.
  - **Where:** the find bar's "in ..." button (or Alt+S) picks the whole project, the current target's files (its sources and tests, and the headers), or the open files. Find in Project, Replace in Project and Find References all use it.
  - **Replace in Project:** Ctrl+Shift+H. Enter in the find field lists the matches, and Enter in the replace field replaces them all. Open files change in the editor, as one undo step each, and stay unsaved for you to look over. Files that aren't open are written. Edit > Undo Replace in Project puts back every file that hasn't changed since. Only files under the project's folder change: `source =` files and incdir headers from outside it belong to other projects, and the status line says how many were left alone.
- **Code navigation, without clangd:** hxide keeps its own index of the project's C: where each function, variable, typedef, struct, union, enum, enumerator and macro is defined and declared, and what each file includes. It covers the project's C files, the `source =` files from outside it and the headers of each `incdir =`, and it's read again as files change. `hxide symbols [NAME]` prints it.
  - **Right-click** in the code for Go to Definition, Go to Declaration, Find References, Rename Symbol, the clipboard, and Find and Replace in Project.
  - **Several places:** a name defined more than once (two `static` helpers, a function each platform file defines) goes to the likeliest: this file's own, then a header it includes or its pair (`foo.c` and `foo.h`), then a file the current target builds. When they're equally likely, a menu lists them.
  - **On an `#include` line**, F12 opens the header: beside the file, then in the incdirs, then anywhere in the project.
  - **Find References** (Shift+F12) lists every use of the name at the caret, in code only (not comments or strings), in the output pane.
  - **Rename Symbol** (F2) changes every use of the name in the project's C files, in code only, like Replace in Project (one undo step per open file, Undo Replace in Project for the rest).
  - **What it doesn't know:** it reads names, not types, so a name is all it goes by. Code in an `#if` that isn't built still counts, and members of structs and methods inside a C++ class aren't in it. Rust uses rust-analyzer only.
- **Keys:**

  | | |
  |---|---|
  | Ctrl+B, Ctrl+Shift+B, Ctrl+T | build, rebuild, test |
  | Ctrl+R, Ctrl+Shift+R | the next configuration, the next target |
  | Ctrl+N, Ctrl+Shift+N | new file, new folder |
  | Ctrl+O, Ctrl+P, Ctrl+W, Ctrl+Shift+W | open a file, go to a file in the project, close the file, close all |
  | Ctrl+Tab, Ctrl+Shift+Tab (or Ctrl+PageDown, Ctrl+PageUp) | the next and previous tab |
  | Ctrl+Shift+O, Ctrl+Shift+PageDown, Ctrl+Shift+PageUp | open a project, the next and previous project |
  | Alt+F, Alt+E, Alt+B, Alt+D | the menus |
  | Esc | stop a run, or close the find bar |
  | Ctrl+S, Ctrl+Shift+S | save, save all |
  | Ctrl+Z, Ctrl+Shift+Z or Ctrl+Y | undo, redo |
  | Ctrl+C, Ctrl+X, Ctrl+V | copy, cut, paste (the whole line when nothing is selected) |
  | Ctrl+A, Ctrl+/ | select all, comment or uncomment lines |
  | Ctrl+Left and Right, Ctrl+Backspace and Delete | by words |
  | Ctrl+Up and Down | scroll without moving the caret |
  | F4 or F8 | the next error |
  | Ctrl+F, Ctrl+H | find, replace in the file (Alt+C case, Alt+W whole words) |
  | Ctrl+Shift+F, Ctrl+Shift+H, Alt+S | find, replace in the project; where (project, target, open files) |
  | F12 or Ctrl+click, Ctrl+F12, Alt+Left | go to the definition, the declaration; go back |
  | Shift+F12, F2 | find references, rename symbol |
  | F5, Shift+F5, F6 | debug or continue, stop debugging, pause |
  | F9, Shift+F9 | breakpoint, watch the name at the caret |
  | F10, F11, Shift+F11 | step over, in, out |
  | Ctrl+Q | quit |
- **Splitters** drag, and the cursor shows which way.
- **Scripting:** `--replay FILE` plays an hxui recording (clicks and keys aimed at surfaces by name), and `--screenshot FILE.ppm` saves the window once everything is idle and quits. `--break FILE:LINE`, `--watch EXPR` and `--run debug` set up a debugging session. That's how the window gets checked, under `xvfb-run -a` so the test windows stay off the screen.

## Building hxide

hxui and hxci are sibling checkouts, as hxui does with hxmix:

```sh
ls ..                               # hxci  hxide  hxui
sudo apt install clang lld lldb     # clang builds projects, lldb's lldb-dap debugs them
make                                # bootstraps build/boot/hxide with the system's cc (HXUI=../hxui)
build/boot/hxide build              # from then on hxide builds itself (dist/linux/debug/hxide)
make test                           # its unit tests (hxci, ../hxci), then the end-to-end checks
```

Without clang installed, `HXIDE_CC=gcc HXIDE_CXX=g++` builds the same way.

**For Windows:** `build/boot/hxide build release -t windows` cross-compiles `dist/windows/release/hxide.exe` with MinGW-w64 (`sudo apt install mingw-w64`). On Windows itself, the Windows release builds it the same way: `hxide.exe build release -t windows`. What differs between the two systems is in `src/plat.h`, with `plat_posix.c` and `plat_win.c` behind it: starting programs and their process groups (a Job object on Windows), pipes, paths, the project lock and the trash (the Recycle Bin). `hxide test release -t windows` runs the unit tests as Windows programs, under wine here.

### Releases with their own toolchain

GitHub builds them: `.github/workflows/release.yml` makes both packages every night that `main` has changed, as the [nightly](https://github.com/MicrogarbageLabs/hxide/releases/tag/nightly) pre-release, and a pushed `v*` tag gets them as a draft release of that name. The Windows package's RISC-V clang is built there once and cached. The scripts below are what it runs, and they work here too.

`tools/release.sh` makes `dist/release-pkg/hxide-VERSION-linux-x86_64/` and its `.tar.xz`: hxide with clang, lld, lldb-dap and clangd from LLVM's official release, the Python that LLVM's lldb was built against, and a sysroot of glibc's and Linux's headers and GCC's runtime from this machine. With it unpacked, nothing else needs installing. hxide puts the folder's `toolchain/bin` first in PATH, and clang finds the sysroot through `clang.cfg` beside it (clangd too). `LICENSES/THIRD_PARTY.md` names each component and its license.

```sh
tools/release.sh LLVM-23.1.8-Linux-X64.tar.zst \
    cpython-3.14.11+20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz \
    llvm-mingw-20261215-ucrt-x86_64.zip v0.2.1
```

The first is from [LLVM's releases](https://github.com/llvm/llvm-project/releases), the second from [python-build-standalone](https://github.com/astral-sh/python-build-standalone/releases), in the Python version of LLVM's `lib/python3.N`, and the third from [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases), on the same LLVM version: its MinGW-w64 headers and libraries let the bundled clang build Windows programs too, as `x86_64-w64-mingw32-gcc`. The folder has `examples/`, which build with it alone. Programs built with the release need the glibc of the machine it was made on, or newer.

`tools/release-windows.sh` makes `hxide-VERSION-windows-x86_64/` and its `.zip`: `hxide.exe`, cross-compiled here, with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases)'s Windows toolchain for x64 (clang, lld, lldb-dap, clangd, the MinGW-w64 headers and libraries, and the Python lldb uses), trimmed of the other Windows processors, and `examples/`, whose thermostat project there builds both its variants for Windows.

```sh
tools/release-windows.sh llvm-mingw-20261215-ucrt-x86_64.zip clang-23.exe v0.2.0
```

llvm-mingw's clang can't build RISC-V programs, so one built here takes its place: `clang-23.exe`, for x86, ARM, AArch64 and RISC-V, made on Windows by `tools\release\build-clang-windows.ps1` from the source of the same LLVM version (an hour or so, and about 5 GB of disk). Everything else in the toolchain stays llvm-mingw's. When llvm-mingw moves to a new LLVM, change the version there and build it again.

One check can't be made here: lldb under wine doesn't stop at breakpoints, so debugging on Windows is checked on Windows itself.

## Use

```sh
hxide init hello            # writes hello.hxproj in this directory
hxide build                 # debug: dist/debug/hello
hxide build release         # dist/release/hello
hxide rebuild               # clean debug, then build it
hxide test --junit out.xml  # build, run the unit tests, exit 1 if any failed
hxide files                 # what's built, what's a test, what's excluded
hxide clean [release]
hxide build size -t pro     # a config of the project's own, for one target: dist/pro/size/
hxide test --all-targets    # each target in turn
hxide targets               # the project's targets and configs
hxide symbols [NAME]        # where each function, type and macro is defined and declared (hxide's own index)
hxide dist                  # the [package]s: dist/packages/FOLDER/ and .tar.gz or .zip
hxide keil release          # NAME.uvprojx for Keil µVision 5, one µVision target per target
hxide import cubemx [DIR]   # NAME.hxproj from STM32CubeMX's CMake project, a target per core
```

`-j N` sets the number of compiles at once (default: one per CPU), and `-v` prints each command. `-p PATH` picks the project file. Otherwise hxide looks in the current directory and then the ones above it.

## Rust

A folder with a `Cargo.toml` is a project, with no `.hxproj` needed:

```sh
cargo new hello && cd hello
hxide build                 # cargo build: dist/debug/hello
hxide test --junit out.xml  # cargo test, read into the same report and JUnit as C tests
hxide clean [release]       # cargo clean, and dist/
```

- **Where things go:** cargo works in `build/cargo/` (its `CARGO_TARGET_DIR`), not `target/`, and the programs it makes are copied to `dist/<config>/`. Debug is cargo's dev profile, and release is `--release`.
- **Errors** are cargo's short form (`src/main.rs:3:5: error[E0425]: ...`), which the output pane opens. A test build's repeated warnings are shown once.
- **Tests:** each `test ... ok/FAILED/ignored` line is read as it comes. A failure gets the file and line where it panicked, and the panic's message. A doctest's place comes from its name. `--filter` goes to the tests.
- **Files:** `src/` is built, and `tests/` and `benches/` are tests. Cargo decides what's built, so there are no include boxes.
- **Finding cargo:** when it isn't in `$PATH`, `$CARGO_HOME/bin` or `~/.cargo/bin` is used, so a window started from the desktop finds it too.
- **A .hxproj beside Cargo.toml** with `build = cargo` adds the keys cargo has no place for: `args =` for the debugged program, and `main = NAME` to pick which program is debugged when there are several.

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
source  = ../lib/x.c       # a file from outside the folder, built in too (objects in build/obj/<config>/ext/)
args    = --verbose in.txt # the program's arguments when it's debugged
env     = ASAN_OPTIONS=detect_leaks=0  # NAME=VALUE: set for the tests and the debugged program

[debug]                    # added on top for this config (default -O0 -g3)
cflags  = -O0 -g3 -fsanitize=address
ldflags = -fsanitize=address

[release]                  # default -O2 -DNDEBUG
cflags  = -O2 -DNDEBUG
```

### Folders, targets and configurations

```ini
# widget.hxproj -- one product, built as several variants
name    = widget
folder  = src tests ../common   # what's in the project; without folder =, everything under the root
defines = USE_LOG               # -D for each, in every target and config

[config size]                   # a configuration of your own, beside debug and release
cflags  = -Os -g

[target basic]                  # a variant: any key from the top, for this target only
defines = WIDGET_BASIC
exclude = src/pro/**

[target pro]
defines = WIDGET_PRO WITH_DISPLAY

[target cli]                    # another program from the same sources
name    = widget-cli            # what it's called: dist/cli/<config>/widget-cli
defines = WIDGET_PRO NO_GUI
exclude = src/gui/**
```

- **Folders:** with `folder =` lines, only the files under them are in the project and shown in the project window. A folder can be outside the root (`../common`): it shows at the top level under its own path, and its objects go under `build/obj/.../ext/`.
- **Targets** are variants of one product. Keys in a `[target NAME]` section apply only when that target is built: lists such as `defines`, `cflags`, `exclude` and `folder` add to the top section's, and single values such as `kind` or `main` replace them. `build` belongs to the whole project. The first target is the default.
- **Several programs:** a target can be a different program, not just a variant: one with its own `main =`, `exclude =` or `kind = lib`. Its `name =` is what it builds (`widget-cli`, or `lib<name>.a`), while the project keeps its own name. `hxide targets` shows what each builds when that differs, and `--all-targets` (Build All Targets in the window) ends with how many built and which didn't.
- **Each target builds into its own folders:** `build/obj/<target>/<config>/` and `dist/<target>/<config>/`. A project without targets keeps `dist/<config>/`.
- **Configurations:** `[debug]` and `[release]` are `[config debug]` and `[config release]`. A config of your own has no flags until you give it some. Config sections take `cflags`, `cxxflags`, `ldflags`, `libs` and `defines`.
- **In the window:** the target dropdown beside the configuration's picks which one is built, tested and debugged, and Build All Targets builds each. The project window shows that target's files, and ticking a file in or out of the build edits that target's section. The target and configuration picked are kept in `.hxide/session`. Saving the project file in the editor reads it again, so new targets, folders and flags show straight away.

- **Sources** are `.c`, `.cc`, `.cpp`, `.cxx`, `.c++`, `.s` and `.S` files. `build/`, `dist/` and hidden directories are never sources.
- **Patterns** work like `.gitignore`. A name with no slash matches at any depth. A slash anchors it to the root, and a trailing slash matches directories only. `*` stays within a folder and `**` crosses folders. `!` brings back something an earlier line excluded.
- **Compilers** are `clang` and `clang++` unless `cc =`/`cxx =` in the file (or its target) or `HXIDE_CC`/`HXIDE_CXX` say otherwise. The file wins, so a target that cross-compiles keeps its compiler. Windows programs are named `NAME.exe`: a MinGW compiler's anywhere, and on Windows whatever isn't built for something else. A program for another system (`--target=riscv32-unknown-elf` in its flags, or `cc = arm-none-eabi-gcc`) keeps its name there too. MinGW programs' tests run under wine when it's installed (see below). C++ objects link with the C++ compiler.
- **Errors** in the file name the line, and unknown keys are errors.

### Packages

`hxide dist` (Build > Make Packages in the window) makes what you hand out: for each `[package NAME]`, a folder that runs where it's unpacked, and an archive of it.

```ini
[package linux]
targets = editor cli                       # their programs: built in release, stripped
files   = fonts LICENSE docs               # files and folders, copied as they are
files   = packaging/README-linux.txt -> README.txt   # ... or under another name
folder  = uml-linux-x86_64                 # default: <name>-<package>

[package windows]
targets = editor-win cli-win               # cc = x86_64-w64-mingw32-gcc: uml.exe, uml-cli.exe
files   = fonts LICENSE packaging/README-windows.txt -> README.txt
crlf    = *.txt                            # Windows line ends for these
folder  = uml-windows-x86_64

[package src]
files   = src include LICENSE README.md    # no targets: just files
archive = none                             # tar.gz, zip or none
```

- **Programs:** each target is built (release, or the config you give: `hxide dist small`), and its program or library copied in and stripped with the `strip` that goes with its compiler (`x86_64-w64-mingw32-strip` for MinGW). `strip = no` keeps the symbols. Two targets that build the same name are refused: give one a `name =` of its own. A package with no `targets =` gets the project's program if the project has no targets, else none.
- **Files:** paths are from the project's root, and a folder is copied whole. `->` gives the next name in the package, which may be in a folder of its own (`TUTORIAL.md -> docs/TUTORIAL.md`).
- **Line ends:** `crlf =` takes patterns like `exclude =` (`*.txt`, `docs/**`, `!keep.txt`), matched in the package. Each line gets one `\r\n`, however it ended before.
- **Archives:** `.zip` when a program in it is a Windows one, else `.tar.gz`. A zip is made with `zip`, or `bsdtar` if there's no `zip`.
- **Where:** `dist/packages/<folder>/` and `dist/packages/<folder>.tar.gz` (or `.zip`), both made afresh each time. `--package NAME` makes just that one, and `hxide targets` lists them.

### STM32CubeMX

`hxide import cubemx [DIR] [--gcc]` writes `NAME.hxproj` from the CMake project STM32CubeMX generates (Project Manager > Toolchain/IDE: CMake). From then on hxide builds it itself: CMake isn't needed or run.
- **A target per program:** each core of a dual-core part (an H745's M7 and M4) is a target named after it: `cm7`, `cm4`. The main core comes first, so it's the default. Each one builds its `.elf` into `dist/cm7/debug/`.
- **The bundled clang:** it builds with `--target=arm-none-eabi` and CubeMX's own `-mcpu`, `-mfpu` and `-mfloat-abi`. It links newlib-nano and libgcc for that core from the release's `toolchain/lib/clang-runtimes/arm-none-eabi`, so nothing needs installing. `--gcc` keeps CubeMX's `arm-none-eabi-gcc` instead, with `--specs=nano.specs`.
- **Settings:** what the cores share (the HAL's include paths, the chip's define, `DEBUG` in `[debug]`) goes at the top. What differs goes in each target: `-mcpu` and `-mfpu`, `CORE_CM7`, the core's `Core/Inc`, its linker script and its map file in `build/`.
- **Sources:** `folder =` lines narrowed by `exclude =`, the hxide way. A library's files that CubeMX doesn't use (another core's, unused HAL modules, `*_template.c`, CMSIS's DSP sources) are excluded. Files beside the program's own sources, such as `Core/Src`, never are, so a file you add there builds without an import.
- **Importing again:** do it after generating in CubeMX. The import's lines end in `# cubemx`, and only those are rewritten. Settings of your own go on lines without it. Keys add up, so a second `defines =` line adds to the first.

It reads CubeMX's CMake files with a small reader of the commands they use (`set`, `list`, `project`, `include`, `add_subdirectory`, `add_executable`, `add_library`, the `target_` commands, a simple `if`, and `$<$<CONFIG:Debug>:...>`), not a CMake. Anything else it meets is named by file and line, along with what it means for the project, such as an `add_custom_command` step hxide doesn't run. [docs/cubemx-import.md](docs/cubemx-import.md) has the design.

### Keil µVision

`hxide keil [CONFIG] [-o FILE]` (or **Build > Export Keil µVision Project** in the window) writes `NAME.uvprojx` beside the project file, for Keil MDK's µVision 5 with Arm Compiler 6. Each hxide target becomes a µVision target of the same name:
- **Files:** that target's sources, in a group per folder. Each µVision target has its own list, so a file one variant leaves out isn't in that variant's list. Tests aren't exported: they run on the host.
- **Options for Target > C/C++ (AC6):** the target's `defines` (and `-D` flags) go in Define, `incdir` (and `-I` flags) in Include Paths, and the rest of `cflags` in Misc Controls. They're CONFIG's flags (debug by default), as the build would use them.
- **Output:** the project's name and kind (a program, or a library with `kind = lib`), into `Objects\<target>\` and `Listings\<target>\`.

Run it again whenever the project changes. hxide replaces only those fields and the file lists, and leaves the rest of the file byte for byte, line ends included. That keeps what you set in µVision:
- **The device:** pick it for one target (Options for Target > Device) and save. On the next export, every target without a device takes that target's device and settings, its RTE components included. A target added to the project later does the same.
- **Everything else µVision owns:** the debugger, flash and linker settings, the scatter file, the RTE components and their `::CMSIS`-style groups.
- **Targets of µVision's own:** a target the project doesn't have is kept, and the export says so.

It says what it couldn't carry over: `ldflags` and `cxxflags` (µVision has one set of compiler flags for C and C++, and armlink takes different options), `libs` that name the host's libraries (`m`, `pthread`; a `.a` or `.lib` file in `libs` is exported, in a `libs` group), and `std.c`/`std.cxx` when a target mixes C and C++ (a C-only target gets `-std=` in Misc Controls). µVision's own language and optimization dropdowns are left as they are, so set those in µVision if Misc Controls isn't enough.

The file has been checked against the layout of a µVision 5 project from Arm's CMSIS examples, with an XML parser, but not yet opened in µVision itself.

## What goes where

```
build/obj/<config>/<source path>.o   objects, with .d (headers read), .cmd (the command) and .log (its output)
build/<config>/<name>-tests          the test binary
build/<config>/run_tests_<name>      ... when the tests use hxci's hxtests.h
build/<config>/run_tests_<file>      ... one per test file with HXTESTS_MAIN(), when several have it
build/<config>/hxci/<suite>/<test>/  an hxci test's out/ folder, log.txt and events.jsonl
build/<config>/test-results.jsonl    the last run's results
build/compile_commands.json          for clangd and the editor
build/cargo/                         a Rust project's cargo files (CARGO_TARGET_DIR)
dist/<config>/<name>                 the program, lib<name>.a or lib<name>.so
dist/<target>/<config>/<name>        ... for a project with targets (and build/obj/<target>/<config>/)
dist/packages/<folder>/              a [package], as it's handed out, and <folder>.tar.gz or .zip beside it
.hxide/session                       the window's breakpoints and watches, and the target and config picked
.hxide/lock                          held while a window has the project open
```

An object is rebuilt when its source or a header it read is newer, or when its command changed (flags, compiler or config). Compiles run in parallel, and each one's output is printed whole when it finishes, so messages don't interleave.

## Examples

[PORTING.md](PORTING.md) turns a Makefile project into a project file, pattern by pattern: sibling checkouts, a platform per target, MinGW, hxci test programs, sanitized tests and `make dist`. It ends with nukesolitaire ported whole and checked against its own `make test` and `make dist`.

[examples/thermostat](examples/thermostat/) is a small product built with hxide: an hxui program in three variants (two for Linux, one for Windows), with hxui and hxci copied into its `lib/`. Its [tutorial](examples/thermostat/TUTORIAL.md) goes through opening a folder, the project tree, picking a variant, building, tests that depend on each other, debugging, and adding a variant.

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

### Tests written with hxci

[hxci](https://github.com/MicrogarbageLabs/hxci) is a test runner whose tests say what they depend on. When a test file includes its `hxtests.h`, `hxide test` runs those tests the way hxci does:

```c
#define HXTESTS_IMPLEMENTATION          /* in one test file */
#include "hxtests.h"

HXTEST(net_init, .outputs = 1) { HXREQUIRE(net_open(hxtests_dir()) == 0); }
HXTEST(net_roundtrip, .deps = { "net_init" }, .timeout_ms = 5000) {
    HXCHECK_EQ_INT(net_echo(hxtests_dep_dir("net_init"), 42), 42);
}

HXTESTS_MAIN()
```

- **What's built:** the test files bring their own `main` (`HXTESTS_MAIN()`), so hxide adds no runner. Add hxtests.h's folder to `incdir =`.
  - **One test file with `HXTESTS_MAIN()`:** every test file goes into one program, `build/<config>/run_tests_<name>`, whose suite is the project's name.
  - **Several, as in a library with a test file per module:** each one is a program of its own, `run_tests_<file>` (`tests/dlist.c` makes `run_tests_dlist`, suite `dlist`). Each is linked with the project's sources and the test files that have no `HXTESTS_MAIN()`, which are helpers they share. These are the names hxci itself finds.
- **Running:** each program lists its tests (`--hxci-list`), and they're run as one set. `--all-targets` runs every target's test programs as one set too, so a test in one target (a `gpu` test on X11) can depend on one in another (a `ui` test on hxui's null platform). Targets with no test files are skipped, not built. Each selected test and what it needs then runs in dependency order, alone in a process (`--hxci-run`), with its own `.timeout_ms`. A test reads what a test it depends on wrote through `hxtests_dep_dir()`.
- **Blocked:** a test whose dependency failed, crashed or was blocked isn't run. It's printed as `BLOCKED`, says which test it waited on, and is listed apart after the failures. JUnit counts it as skipped. A dependency may be in another test program (`.deps = { "dlist/push" }`); one in no program built blocks it.
- **Failures:** each failed assert is printed under its test with its place, from the test's events file, and the output pane opens it. The test's own output is kept in `log.txt`, and its last 20 lines are shown when it doesn't pass.
- **A filter:** `--filter NAME` runs the tests whose id has NAME, and what they need.
- **Exit code:** 1 if anything failed, crashed, timed out or was blocked.
- **Windows tests:** a MinGW target's test programs (`run_tests_<name>.exe`) run under `wine` when it's installed, the same way: Ctrl+T on that target, or `hxide test -t windows`. Each test gets 5 s more than its timeout for wine to start, and wine's own messages are quieted (`WINEDEBUG` turns them back on). `HXIDE_WINE` names another wine, and `HXIDE_WINE=none` leaves them unrun. Windows can't open a path longer than 259 characters, so a project deep in the file system warns when its test program's path is too long.
- **`env =`** in the project sets variables for the tests (and for the program when it's debugged), such as `ASAN_OPTIONS=detect_leaks=0`.

What hxide doesn't do of hxci's: running tests in parallel, the result cache and `--affected`. Use `hxci run` for those. Rust tests written with hxci's crate run under `cargo test` as before, without the blocked count.

## In CI

```yaml
- run: sudo apt-get install -y clang
- run: make && build/boot/hxide build release && build/boot/hxide test --junit results.xml
```

## Tests

The unit tests are written with hxci, like the other hx projects: each `tests/*_test.c` is a program of its own (`build/debug/run_tests_edit_test`, suite `edit`), and `hxide test` runs them as one set. `make test` runs them, then `tests/run.sh`.

| | What |
|---|---|
| `tests/proj_test.c` (8 tests, `hxide test`) | glob and gitignore matching, word splitting with quotes, loading a project and sorting its files into source, test and excluded, finding it from a subdirectory, and error messages with line numbers (packages' mistakes too); targets (the first by default, lists adding and single values replacing, an unknown one named), configs of your own, and folders from outside the root |
| `tests/symidx_test.c` (8 tests) | hxide's own symbol index: functions declared and defined (a pointer to a function returned, `__attribute__` skipped), variables (extern, several in one line, arrays, initialised structs, pointers to functions), structs, unions, enums and their enumerators, typedefs of each (and of a pointer to a function), `#define`s (continued ones too) and `#include`s, a macro's use like `HXTEST(x) { }` not taken for a function, `extern "C"` and namespaces, C++ methods defined outside their class; nothing from comments, strings or function bodies; references in code only; files read again, dropped and swept |
| `tests/edit_test.c` (12 tests) | the text model: undo a word at a time and back to unmodified, typing over a selection, Enter's indent and braces, soft-tab backspace, block indent and outdent, comments, word and line moves through UTF-8 and tabs, word and line selection, find wrapping both ways with case and whole word, replace and replace all as one step, a list of places replaced as one step (as rename does), paste and CRLF round trips, permissions kept |
| `tests/hilite_test.c` (5 tests) | the C/C++ lexer: keywords, types, numbers, strings with escapes, directives and `<headers>`, continued `#define`s, block comments across lines. The Rust lexer: keywords, types and capitalised names, macros, attributes, lifetimes and char literals, `0..10` ranges, raw strings, strings and comments across lines |
| `tests/cargo_test.c` (3 tests) | reading `cargo test` output: passes, failures with where they panicked and the message, ignored tests with their reason, doctests' places; a Cargo.toml found from a folder inside it, its package name, program or library, Rust file classes, and a `.hxproj` with `build = cargo` beside it |
| `tests/json_test.c` (4 tests) | the JSON clangd sends: nested lookups, escapes and surrogate pairs, broken input refused, too-deep input refused without a stack overflow, strings written and read back |
| `tests/lsp_test.c` (3 tests) | the language server client against `tests/fake_lsp.py`: messages sent before `initialize` is answered wait and go after `initialized`, diagnostics, completion and definition, UTF-8 columns agreed, a clean shutdown, a server that isn't there; URIs with spaces and `#` |
| `tests/debug_test.c` (3 tests) | a session with the real `lldb-dap` (skipped without it or clang) on a program built for the test: a breakpoint verified and hit with its arguments and `env =` passed, the frames' names, lines and files, locals of the top frame and of a caller opened, a step showing the caller's `count` change through a pointer and marked, what stays open across steps, a struct seen through a pointer changing, watches evaluated in a chosen frame, the program's output and exit code. Also an adapter that isn't there, and breakpoints moving with edited lines |
| `tests/fileops_test.c` (3 tests) | making files and folders (with the folders above them, and not twice); copying a folder whole (modes kept, links staying links), not over what's there or into itself; moving; names not taken ("x copy.c", "x copy 2.c"); the trash, in a trash of the test's own: a folder moved whole with what's in it, its `.trashinfo` with the original path (spaces escaped) and the date, a second thing of the same name getting `.2`, and refusing what isn't there, `/`, and what's already in the trash |
| `tests/hxci_test.c` (5 tests) | hxci's tests: a pass needing its end event, a failure placed where its first assert failed with notes kept, crashes, timeouts and harness errors; only a real `#include` of hxtests.h counting; blocked tests counted apart and in JUnit as skipped |
| `tests/cubemx_test.c` (6 tests) | `hxide import cubemx`: a single-core project in CubeMX's CMake form (flags made clang's, configs from generator expressions, sources as folders and excludes, a file of yours not excluded, what didn't carry over named), the same with `--gcc`, a dual-core one (a target per core named after it, the main core first, shared settings at the top, each core's own in its target, the name from the `.ioc`), CMake's scopes and conditions, and re-importing (marked lines replaced section by section, your own kept, a new target added, nothing moving when nothing changed) |
| `tests/model_test.c` (8 tests) | the window's model without the window: the file tree's rows and order, rescans keeping folders open; the explorer's rows leaving out what isn't built, with the outside `source =` files grouped at the end; excluding and bringing back a file with the fewest line changes, including inside an excluded folder, and in the loaded target's section; folders from outside the root at the top level; Build Options' reading and setting of one key in one section (spacing and comments kept, extra lines dropped, new lines after the section's last setting, a missing `[debug]` made at the end); reading compiler, linker and test-failure lines, hxci's included; text lines, tabs, CRLF and binary files |
| `tests/run.sh` (131 checks) | throwaway projects. Building and running a program; doing nothing when nothing changed; warnings of up-to-date files shown again; a header change rebuilding only its user; changed flags rebuilding everything; release apart from debug; clean leaving the project's own files in `dist/`; a compile error with its location, then the fix; excluding and bringing back files; C and C++ in one program; static and shared libraries; tests that pass, fail, crash, hang, skip and stop on REQUIRE, with their JUnit XML and a filter; clean; targets built one at a time and all together into their own folders, a config of your own, folders from outside the root, unknown targets and configs named, and cleaning one target; tests written with hxci's hxtests.h (when it's found), with a dependency's output read, a failure blocking its dependent, an assert's place, a timeout, JUnit and a filter bringing what it needs; targets that are different programs (an editor, a command line and a library, with names of their own; Build All Targets saying which failed); packages (programs built in release and stripped, a folder copied whole, a file renamed, the archive's contents, a package of files only with no archive, a MinGW package zipped and stripped by MinGW's strip with Windows line ends, two programs of one name, an unknown package, a missing file, an unknown key); `hxide symbols` finding a declaration in an incdir and the definition, macros and statics but no parameters, and an unknown name; a test program per file with `HXTESTS_MAIN()`, sharing a helper file, a dependency in another program, `env =` and a bad one; tests across targets (blocked alone, saying why; run as one set by `--all-targets`, each with its target's `env =`; a target without tests not built); the thermostat example's two Linux variants passing their tests, a broken one blocking what depends on it, and its Windows variant cross-compiling (with MinGW-w64) and passing its tests under wine; a MinGW project's hxci tests under wine (a Windows API call, a dependency's output, a failed check's place, what it blocks, a crash, a timeout, the counts, and `HXIDE_WINE=none`); exporting it for Keil µVision (each target's files, defines, include paths and flags; what isn't exported; a second export keeping a device, RTE components, a µVision target of its own and Windows line ends, giving the device to targets without one and to a new target, changing nothing when nothing changed; `-o` into another folder); importing a CubeMX dual-core project made by `tests/cubemx/make-tree.sh` (a target per core with its own `.elf`, each core's files and flags and none of what CubeMX doesn't use, a file you add building with no import, importing again keeping your line and taking CubeMX's change for that core only, nothing changing the third time; with `arm-none-eabi-gcc` installed, both cores built with `--gcc` for their own FPUs), a single-core one, and a folder that isn't one; a missing compiler. With cargo installed, a Rust project: found from a subfolder, built into `build/cargo` and `dist/`, nothing rebuilt when nothing changed, failing tests with where they panicked, JUnit, a filter, a compile error's place, release, clean and rebuild |

## Roadmap

1. ~~**Build and test from the command line.**~~
2. ~~**The window:** a file tree that marks files included or excluded, build output with clickable errors, and a read-only code view.~~
3. **Editing.** ~~Editing, undo, find and replace, project search, C/C++ colours, clangd completion, go to definition and diagnostics.~~ ~~Replacing across the project, references and rename, and going to definitions without clangd.~~ Still to come: hover info and signature help, and tree-sitter in place of the lexer.
4. ~~**Debugging** through `lldb-dap`: breakpoints, stepping, the call stack with each frame's locals expanding on demand, watches.~~ Still to come: conditional breakpoints, values on hover, editing a value, and threads other than the one that stopped.
5. ~~**Rust:** `cargo` builds and tests, rust-analyzer, Rust colours, and the same debugger with Rust's formatters.~~
6. **Microcontrollers:** RP2040 over SWD through `probe-rs`'s DAP server, then more targets.

## License

hxide is released into the public domain under [CC0 1.0](LICENSE). The self-contained release bundles software under other licenses: its `LICENSES/THIRD_PARTY.md` lists them.
