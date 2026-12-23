# Design: `hxide import cubemx`

Status: built (2026-12-23), in `src/cubemx.c`. It has been checked against CubeMX-shaped projects (`tests/cubemx/make-tree.sh`, in the form of a recent CubeMX's real output), not yet against a real H745 project. The first board is the STM32H745, a dual-core part (Cortex-M7 and Cortex-M4), for MicrogarbageOS.

## What it does

```sh
hxide import cubemx [DIR] [--gcc]   # DIR: a CubeMX project generated with Toolchain/IDE = CMake (default: .)
```

It reads the CMake project that STM32CubeMX generates and writes `NAME.hxproj` beside it. After that, hxide builds, tests and debugs the project as it does any other: CMake isn't needed or run. Running the import again after a change in CubeMX updates what came from CubeMX and keeps your own lines.

## What CubeMX generates (CMake)

From a recent CubeMX's real output (a single-core H743):

| File | What's in it | Who owns it |
|---|---|---|
| `CMakeLists.txt` | `project()`, `add_executable(${CMAKE_PROJECT_NAME})`, `add_subdirectory(cmake/stm32cubemx)`, then empty `target_sources` / `target_include_directories` / `target_compile_definitions` / `target_link_libraries` blocks "for user sources" | CubeMX writes it once; then it's yours. You may add sources, subdirectories with libraries of their own, and so on. |
| `cmake/stm32cubemx/CMakeLists.txt` | `set(MX_Defines_Syms ...)` (with `$<$<CONFIG:Debug>:DEBUG>`), `set(MX_Include_Dirs ...)`, `set(MX_Application_Src ...)`, `set(STM32_Drivers_Src ...)`, one `set(<Middleware>_Src ...)` per middleware (FreeRTOS, FatFs...), OBJECT libraries made of them, all linked into the executable. Paths are `${CMAKE_CURRENT_SOURCE_DIR}/../../...`. | CubeMX: rewritten each time it generates. |
| `cmake/gcc-arm-none-eabi.cmake` | the toolchain: `TOOLCHAIN_PREFIX arm-none-eabi-`, `TARGET_FLAGS "-mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard"`, `CMAKE_C_FLAGS` (`-Wall -fdata-sections -ffunction-sections -fstack-usage`), `_DEBUG` `-O0 -g3` and `_RELEASE` `-Os -g0`, and `CMAKE_EXE_LINKER_FLAGS`: `-T "${CMAKE_SOURCE_DIR}/<CHIP>_FLASH.ld" --specs=nano.specs -Wl,-Map=... -Wl,--gc-sections -Wl,--print-memory-usage`, `TOOLCHAIN_LINK_LIBRARIES m` | CubeMX |
| `CMakePresets.json` | Debug and Release presets that name the toolchain file | CubeMX |

A dual-core part repeats this for each core (`CM7/` and `CM4/`, each with its own toolchain flags and linker script), with shared `Drivers/` and `Common/`. **The exact dual-core layout still has to be checked against real output**: no dual-core CMake project could be found to study. The design doesn't depend on it, because it treats each `add_executable` as one program.

## How it reads CMake

A small reader of the commands CubeMX's files use, not a CMake. It handles:
- **Commands:** `set`, `list(APPEND)`, `project`, `add_executable`, `add_library` (INTERFACE, OBJECT, STATIC), `add_subdirectory`, `include`, `target_sources`, `target_include_directories`, `target_compile_definitions`, `target_compile_options`, `target_link_options`, `target_link_directories`, `target_link_libraries` (following libraries to their sources, includes and defines), and `if(NOT CMAKE_BUILD_TYPE)`.
- **Variables:** `${...}`, with `CMAKE_CURRENT_SOURCE_DIR`, `CMAKE_SOURCE_DIR` and `CMAKE_PROJECT_NAME` set as CMake would.
- **Generator expressions:** `$<$<CONFIG:Debug>:X>` and `$<$<CONFIG:Release>:X>` go into the `[debug]` and `[release]` sections.
- **Ignored:** `message`, `enable_language`, `cmake_minimum_required`, `set_target_properties`, and the `CMAKE_*_STANDARD` settings, except that C's and C++'s standards become `std.c` and `std.cxx`.
- **The toolchain file** is found through `CMakePresets.json`'s `toolchainFile`, or else in `cmake/*.cmake`.

Anything else it meets (another command, a generator expression it doesn't know, an `if` on something else) is reported by file and line, and not guessed at. The import still writes what it could, and says what to check.

## What it writes

One `[target]` per program, named after its folder (`cm7`, `cm4`). A single-core project has no targets. For the H745 it writes about this (shortened):

```ini
# h745.hxproj -- imported from STM32CubeMX's CMake project by `hxide import cubemx`.
# Lines ending in "# cubemx" are CubeMX's: the next import rewrites them. Add your own lines
# without it (keys add up, so a second "defines =" line adds to the first).

name    = h745                                          # cubemx
std.c   = c11                                           # cubemx
cflags  = -Wall -fdata-sections -ffunction-sections     # cubemx
defines = USE_HAL_DRIVER STM32H745xx                    # cubemx
incdir  = Drivers/STM32H7xx_HAL_Driver/Inc Drivers/CMSIS/Include ...   # cubemx

[debug]
cflags  = -O0 -g3                                       # cubemx
defines = DEBUG                                         # cubemx
[release]
cflags  = -Os -g0                                       # cubemx

[target cm7]
name    = h745_CM7.elf                                  # cubemx
cc      = arm-none-eabi-gcc                             # cubemx
cflags  = -mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard   # cubemx
defines = CORE_CM7                                      # cubemx
incdir  = CM7/Core/Inc                                  # cubemx
folder  = CM7 Common Drivers                            # cubemx
exclude = Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_sai.c ...   # cubemx
ldflags = -mcpu=cortex-m7 ... -T CM7/STM32H745XIHX_FLASH.ld --specs=nano.specs -Wl,--gc-sections -Wl,--print-memory-usage   # cubemx
libs    = m                                             # cubemx

[target cm4]
...the same for the M4: -mcpu=cortex-m4 -mfpu=fpv4-sp-d16, CORE_CM4, CM4/...
```

**Sources go the hxide way:** `folder =` lines narrowed by `exclude =`, not a list of files. The folders are the smallest set holding every source the CMake names. The excludes are the source files in them that it doesn't name: another core's files, HAL modules this core doesn't use, and ST's `*_template.c`. So a file you add to `CM7/Core/Src` builds at once, with no import and no editing, as in any hxide project. Settings both cores share go at the top. What differs goes in each target.

**Running it again** replaces the `# cubemx` lines in place, and adds or drops some if CubeMX's set changed. Your own lines and comments stay as they are, in the same way hxide's Build Options dialog edits the file now. Sources you added to the top `CMakeLists.txt` are read too, but in a project that hxide now builds, the natural place for them is just the folder.

## As built: what changed from the design

- **Program names:** a target is named after its core (`cm7`, `cm4`, from `-mcpu=cortex-mN`), not its folder. A single-core project gets one target too (`cm7`), so its program can keep CubeMX's `.elf` name. The main (biggest) core comes first, so it's the default.
- **Dual core:** a project with no top-level `CMakeLists.txt` (or none that makes a program) is read folder by folder. Each folder with a `CMakeLists.txt` is a CMake project of its own, with its own toolchain file. The project's name then comes from the `.ioc` file.
- **Excludes:** the excludes leave out a library's files that CubeMX doesn't use. Files beside or under the program's own sources (CubeMX's `MX_Application_Src`, and the top `CMakeLists.txt`'s "user sources": `Core/Src`) are never excluded. So a file of yours there builds, at the next import too.
- **The compiler:** it's the bundled clang (see below), and `--gcc` keeps CubeMX's `arm-none-eabi-gcc`.

## The compiler: clang and the release's Cortex-M runtimes

By default the import writes `cc = clang`, `--target=arm-none-eabi` and CubeMX's own `-mcpu`, `-mfpu` and `-mfloat-abi`, in cflags and ldflags both. It drops `--specs=nano.specs`, because the runtimes' C library is newlib-nano. It turns `--specs=nosys.specs` into `libs = nosys`, and puts the map file in `build/`. The release brings the rest, built by `tools/release/cortex-m-runtimes.sh` from Ubuntu's `gcc-arm-none-eabi` and `libnewlib-arm-none-eabi`:
- **`toolchain/lib/clang-runtimes/arm-none-eabi/`** (not `lib/clang-runtimes` itself, where clang looks for every bare-metal target, RISC-V too):
  - `multilib.yaml`, which clang reads to pick a variant from the target triple, `-mfpu` and `-mfloat-abi`;
  - newlib's headers, once, in `include/`;
  - per variant, `thumb/<variant>/lib/`: newlib-nano as `libc.a`, `libm`, `libnosys`, `libgcc`, and a `crt0.o` with `crti.o` and `crtn.o` linked into it, because newlib's `__libc_init_array` calls `_init`.

  There are 13 variants: GCC's Cortex-M ones (v6-m, v7-m, v7e-m with no FPU, single or double precision, softfp or hard, v8-m.base, v8-m.main). An M7 with the single-precision FPU maps to the M4F's. It's about 32 MB unpacked.
- **`toolchain/bin/arm-unknown-none-eabi.cfg`,** which clang reads for `--target=arm-none-eabi` after `clang.cfg`, so it can replace that file's Linux sysroot:
  - `--sysroot` to those runtimes;
  - `-idirafter` to the shared headers (clang 23's `multilib.yaml` has no shared include folder);
  - `-fuse-ld=lld` and `-rtlib=libgcc`;
  - `-unwindlib=none`, since the Windows `clang-23.exe` defaults to libunwind, which clang won't combine with libgcc.

Checked on Linux, and on Windows under wine:
- **Builds:** both H745 cores' `.elf`s are built for their own FPU (FPv5-D16 for the M7, VFPv4-D16 for the M4), with newlib-nano's `printf`, `malloc` and `_init` linked in.
- **clangd:** its `--check` passes with no errors, using the compile commands' `clang` through the release's PATH.

## Still to do

- **Run and Debug** on an ARM target can't start the program here. Until probe-rs is wired in, they should say that it needs a probe, not try to run the `.elf`.
- **clangd with `--gcc`:** it needs `--query-driver=<the cc's path>` to know `arm-none-eabi-gcc`'s own headers. With clang it's not needed.
- **A menu item:** File > Import CubeMX Project... running the same import.
- **`.bin` and `.hex`:** a `[package]` could make them with objcopy. Flashing through a probe takes the `.elf`.
- **Cortex-M55 and M85** (v8.1-m with MVE) have no runtimes yet.
- **Real output:** importing a real H745 project from CubeMX, and checking it against what CMake builds from the same files.
