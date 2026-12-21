# Tutorial: a thermostat in hxide

This folder is a small product: a thermostat's control panel. It's drawn with
[hxui](https://github.com/MicrogarbageLabs/hxui) and tested with
[hxci](https://github.com/MicrogarbageLabs/hxci), and it comes in three variants:

| Target | What it is |
|---|---|
| `basic` | Linux. Setpoint 15 to 25 °C. |
| `pro` | Linux. Setpoint 5 to 30 °C, a Boost button, and °F. |
| `pro-windows` | `pro` for Windows, cross-compiled with MinGW-w64. |

The tutorial covers these steps:
1. Open the folder in hxide.
2. Find your way around the project.
3. Pick a variant.
4. Build and run it.
5. Run its tests, then break one.
6. Debug it.
7. Make a variant of your own.
8. Start a project of your own from a plain folder.
9. Hand it to Keil µVision.

## What's here

```
thermostat/
  thermostat.hxproj      the project: its folders, variants and configurations
  src/thermo.c, .h       the logic: setpoint, heating on and off, the simulated room
  src/main.c             the window, drawn with hxui
  tests/thermo_test.c    the logic's tests, written with hxci's hxtests.h
  lib/hxui/              hxui's sources: the core, X11 and Windows
  lib/hxci/              hxci's header
  lib/update.sh          copies newer hxui and hxci into lib/
```

The libraries are copied in, so the folder builds on its own without fetching anything. Both are public domain (CC0), and each has a `VERSION` file naming the commit it came from.

## 1. Open the folder

With hxide's release for Linux, there's nothing to set up: it has its own clang, and this example is in its `examples/` folder. Run `hxide` there and skip to the ways of opening it below.

From a checkout instead, first build hxide, from the top of the hxide checkout (it needs clang, or `HXIDE_CC=gcc`):

```sh
make
```

There are three ways to open the example.

- **From its folder:** hxide looks for a project file there, then in the folders above.

  ```sh
  cd examples/thermostat
  ../../build/boot/hxide
  ```

- **From anywhere:** `-p` takes a folder or a `.hxproj` file.

  ```sh
  build/boot/hxide -p examples/thermostat
  ```

- **From the window:** use **File > Open Project** (Ctrl+Shift+O), or the **+** after the project tabs.
  1. Type or click your way to `examples/thermostat/`, then press Enter.
  2. A folder with a `.hxproj` in it opens as that project. You can also pick the `.hxproj` file itself.
  3. The project opens in a tab of its own beside any others you have open.

Opening it is safe: nothing is built until you ask.

## 2. Find your way around

The left side has two parts:

- **Project** (top): only what the project is made of. Here that's the three folders named in the project file:

  ```ini
  folder  = src tests lib
  ```

  Files outside those folders aren't part of the project, even when they're under its root.

  - **Tick boxes:** each source file has one. Unticking a file leaves it out of the build. hxide writes that into `thermostat.hxproj` for you, under the variant you have picked.
  - **Struck-through files** are the ones left out of the build. Open `lib/hxui/src`: one of `plat_x11.c` and `plat_win32.c` is struck through, depending on the variant.
  - **Test files** are tagged `test`.
- **Files** (bottom): everything on disk, starting at the project folder. That includes `build/` and `dist/` once you've built.

Click `src/thermo.c` to open it. After the first build, clangd knows the project's flags, and Ctrl+click or F12 goes to a definition.

## 3. Pick a variant

The toolbar has two dropdowns.
- **Configuration:** `debug`, `release`, and `small` (a configuration of the project's own).
- **Target:** `basic`, `pro` or `pro-windows`.

Ctrl+R moves to the next configuration and Ctrl+Shift+R to the next target. hxide remembers your choice for the next time you open the project.

The variants are sections of `thermostat.hxproj`. Lists in a section (`defines`, `exclude`, `libs` and the like) add to the top of the file, and single values (`cc`) replace it:

```ini
[target pro]
defines = THERMO_PRO                      # the code checks #ifdef THERMO_PRO
exclude = !lib/hxui/src/plat_x11.c        # bring back the X11 platform
libs    = dl pthread
```

Pick `pro`. In the project tree, `plat_x11.c` comes back and `plat_win32.c` stays struck through.

**Build Options** (Build > Build Options, Alt+F7, or the sliders button on the toolbar) shows the same settings as a form. Across the top, pick where a setting goes:
- **Whole project:** the top of the file, used by every target.
- **A target:** `basic`, `pro` or `pro-windows`.
- **A configuration:** `debug`, `release` or `small`.

Each field is one key of that section. A target's empty fields hint at what the whole project already says there, and the box at the bottom shows the compile and link commands in effect. Change something and press OK. hxide writes only that key into that section, keeping the file's comments, and reads the project again.

## 4. Build and run

1. Press **Ctrl+B** (or the hammer). The output pane shows each compile, and the result goes to `dist/pro/debug/thermostat`. Each variant and configuration gets its own folder, so switching variants doesn't rebuild the others.
2. Press **F5** to run it under the debugger.
3. Try the window: **Up** and **Down** (or **−** and **+**) change the setpoint. The ring turns orange while it heats, and the simulated room warms and cools. **Boost** and **°C** show only in `pro`. **Esc** closes it.

**Building every variant:** **Build > Build All Targets** builds them one after another, `pro-windows` included.

**The Windows variant** needs MinGW-w64. hxide's Linux release has it built in; from a checkout, install it (`sudo apt install gcc-mingw-w64-x86-64`). Its section names the compiler itself, so it cross-compiles while the others use clang:

```ini
[target pro-windows]
cc      = x86_64-w64-mingw32-gcc
exclude = !lib/hxui/src/plat_win32.c
libs    = gdi32 user32
ldflags = -static
```

It builds `dist/pro-windows/<config>/thermostat.exe`. Copy that to a Windows PC, or run it here with `wine`.

With wine installed (`sudo apt install wine`), **Ctrl+T** on `pro-windows` runs the Windows build of the tests too, under wine: the same seven tests, built by MinGW and run as Windows programs.

## 5. Run the tests, then break one

Pick `basic` or `pro`, then press **Ctrl+T**. hxide builds `tests/thermo_test.c` into `build/basic/debug/run_tests_thermostat` and runs every test in its own process:

```
PASS    thermostat/range_is_the_variants (1.7 ms)
PASS    thermostat/setpoint_is_clamped_and_rounded (1.1 ms)
PASS    thermostat/heats_below_and_stops_above (0.8 ms)
PASS    thermostat/formats_both_units (1.1 ms)
PASS    thermostat/simulate_a_day (1.7 ms)
PASS    thermostat/holds_the_setpoint (1.1 ms)
6 passed, 0 failed, 0 crashed, 0 skipped, 0 blocked
```

`pro` adds a test of its own (`boost_heats_then_hands_back`), inside `#ifdef THERMO_PRO`.

**Dependencies between tests:** the tests declare what they depend on, and hxide runs dependencies first.
- `simulate_a_day` depends on `heats_below_and_stops_above`. It writes a day's log to its own folder, which `hxtests_dir()` gives it.
- `holds_the_setpoint` depends on `simulate_a_day`. It reads that log through `hxtests_dep_dir("simulate_a_day")`.

```c
HXTEST(simulate_a_day, .deps = { "heats_below_and_stops_above" }, .outputs = 1, .timeout_ms = 5000)
HXTEST(holds_the_setpoint, .deps = { "simulate_a_day" })
```

**Break one on purpose:**
1. In `src/thermo.c`, change the heating's dead band from 0.3 to 3.0:

   ```c
   #define BAND 3.0
   ```

2. Save (Ctrl+S) and press **Ctrl+T** again:

   ```
   FAIL    thermostat/heats_below_and_stops_above (1.9 ms)
           tests/thermo_test.c:45: check failed: thermo_control(&t) == 1 [0 vs 1]
           tests/thermo_test.c:47: check failed: thermo_control(&t) == 1 [0 vs 1]
   BLOCKED thermostat/simulate_a_day (thermostat/heats_below_and_stops_above didn't pass)
   BLOCKED thermostat/holds_the_setpoint (thermostat/simulate_a_day was blocked)
   ```

What you see:
- **The failure:** the failed check is red. Click its line in the output pane to jump to `tests/thermo_test.c:45`.
- **The blocked tests:** the two tests that depend on it didn't run. Running them would only fail again for the same reason. They're shown in yellow and listed apart under "blocked". The status bar counts them: *1 failed, 2 blocked, 3 passed*.

Put `BAND` back to 0.3 when you're done.

For CI, `hxide test -t basic --junit results.xml` writes the same results as JUnit XML. Blocked tests count as skipped there.

## 6. Debug it

1. Open `src/thermo.c` and click on the first line inside `thermo_tick`.
2. Press **F9** to set a breakpoint.
3. Pick `pro` and press **F5**.

The thermostat's window opens. Within a quarter of a second, the simulation's clock calls `thermo_tick` and the program stops at your breakpoint.

On the right is the call stack: `thermo_tick` ← `on` (the window's event handler in `main.c`) ← hxui's event loop ← `main`.
- **Variables:** open `t` to see `setpoint`, `room` and `heating`.
- **Watches:** put the caret on a name and press **Shift+F9** to watch it.
- **Stepping:** F10 steps over a line. On `thermo_control(t);`, press F11 to step into it, then watch `heating` change in the debug pane. Shift+F11 steps out, and F5 continues to the clock's next tick.
- **Stopping:** Shift+F5 stops the program.

Debugging works the same in every Linux variant. In `pro`, the compiler includes the `#ifdef THERMO_PRO` code, so that's the code you step through.

## 7. Make a variant of your own

Your products may have more variants than this, often five or so. To add one:

1. Click `thermostat.hxproj` in the project tree to open it.
2. Add a section at the end:

   ```ini
   [target eco]
   defines = THERMO_BASIC ECO_MODE
   exclude = !lib/hxui/src/plat_x11.c
   libs    = dl pthread
   ```

3. Save it. hxide reads the project again straight away, and `eco` appears in the target dropdown.
4. Open Build Options (Alt+F7) and pick `eco` to give it flags of its own. For example, `-Os` under C and C++ flags.
5. Use `#ifdef ECO_MODE` in the code for what differs.

Other things you can put in a section:
- **More folders:** `folder = ../common` in the top section adds a folder from outside the project. It shows at the top of the project tree under its own path.
- **A configuration of your own:** this file's `[config small]` is one. It appears beside `debug` and `release`.

From the command line:

```sh
hxide targets                    # the variants and configurations
hxide build release -t eco       # dist/eco/release/thermostat
hxide test --all-targets         # every variant's tests in turn
hxide clean -t eco               # just that variant's output
```

## 8. Start from a plain folder

When a folder has no project file, Open Project offers to make one:
1. Type the folder and press Enter. hxide says there's no project file there.
2. Press Enter again. It writes `<folder>.hxproj`, which builds every C and C++ file in the folder, and opens it.

`hxide init` in the folder does the same from the command line. Then edit the file to add `folder =`, targets and configurations as above.

## 9. Hand it to Keil µVision

If your firmware is built with Keil MDK, hxide can write the µVision project for you, one µVision target per variant:

```sh
hxide keil release
```

Or use **Build > Export Keil µVision Project** in the window, which takes the configuration picked in the toolbar. This writes `thermostat.uvprojx`, with the targets `basic`, `pro` and `pro-windows`. Each target lists its own files, in a group per folder: `pro-windows` has `plat_win32.c` and the others have `plat_x11.c`. Each target's defines, include folders and flags are in **Options for Target > C/C++ (AC6)**.

The thermostat itself is a desktop program, so µVision can't build it for a microcontroller. The export shows what your own firmware project would get.

What it says at the end matters. Here the libraries (`m dl pthread gdi32 user32`) and `pro-windows`'s `-static` aren't exported, because µVision links its own C library.

Then, in µVision:
1. Open `thermostat.uvprojx`.
2. Pick the device for one target (Options for Target > Device), and save.
3. Run `hxide keil release` again. Every target now has that device, and RTE components you added to the first target are shared with the rest.

Export again whenever you add a file, a define or a variant (the `eco` one from step 7, say). hxide only rewrites the file lists and the C/C++ fields, so your device, debugger, flash and linker settings stay.

## Updating the libraries

```sh
lib/update.sh                       # the latest hxui and hxci from GitHub
lib/update.sh ~/src/hxui ~/src/hxci # or from checkouts you have (their committed files)
```

It replaces `lib/hxui/` and `lib/hxci/` with just the files this example builds with, and writes which commit each came from into its `VERSION` file.
