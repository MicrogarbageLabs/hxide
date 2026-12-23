hxide @VER@ for Linux x86-64
=============================

A minimalist IDE and debugger for C and C++, with everything it needs in this folder:
clang and lld to build, lldb-dap to debug, clangd for completion and going to definitions,
and the C library's headers to build against. Nothing else needs installing.

    ./hxide                      the window, in the project here (or: ./hxide ide --project DIR)
    ./hxide init NAME            start a project: NAME.hxproj
    ./hxide build [release]      build it
    ./hxide test                 build and run its tests
    ./hxide --help               everything else

To run it from anywhere, link it into your PATH (it finds its toolchain through the link):

    ln -s "$PWD/hxide" ~/.local/bin/hxide

What's here:

    hxide                 hxide itself
    include/hxtest.h      the unit-test header for projects that don't use hxci
    toolchain/bin/        clang, clang++, ld.lld, llvm-ar (as ar), llvm-strip (as strip),
                          lldb-dap, lldb-server and clangd, from LLVM's official release.
                          hxide puts this folder first in PATH, so it uses these.
                          A project's cc = or HXIDE_CC still picks another compiler.
    toolchain/lib/        liblldb and the Python 3.14 it runs its scripts in, ncurses,
                          and clang's headers and sanitizer runtimes
    toolchain/sysroot/    glibc's headers and libraries to link against, Linux's headers,
                          and GCC's runtime and libstdc++ (for C++)
    toolchain/mingw/      MinGW-w64 for x64: with cc = x86_64-w64-mingw32-gcc a target
                          builds Windows programs (their tests run under wine, if you have it)
    toolchain/lib/clang-runtimes/arm-none-eabi/
                          newlib-nano and libgcc for Cortex-M microcontrollers: clang builds
                          for them with --target=arm-none-eabi -mcpu=cortex-m7 (and -mfpu,
                          -mfloat-abi). hxide import cubemx turns an STM32CubeMX project (its
                          CMake output) into a project, a target per core
    examples/             a small product in three variants, two for Linux and one for
                          Windows: examples/thermostat/TUTORIAL.md goes through it
    LICENSES/             the licenses of everything above: see LICENSES/THIRD_PARTY.md

Needs: Linux x86-64 with glibc @GLIBC@ or newer (Ubuntu 24.04, Debian 13, Fedora 40, or later),
and for the window, X11 (or XWayland) and OpenGL ES, which a desktop already has.
Programs built here need the same glibc or newer to run.

Not included: Rust (install it with rustup), and wine to run Windows programs here.

Source: https://github.com/MicrogarbageLabs/hxide
