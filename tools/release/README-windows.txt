hxide @VER@ for Windows x64
============================

A minimalist IDE and debugger for C and C++, with everything it needs in this folder:
clang and lld to build, lldb-dap to debug, clangd for completion and going to definitions,
and the MinGW-w64 headers and libraries to build Windows programs with. Nothing else needs
installing.

Double-click hxide.exe to open the window, or from a terminal (cmd or PowerShell):

    hxide.exe                    the window, in the project here (or: hxide.exe ide --project DIR)
    hxide.exe init NAME          start a project: NAME.hxproj
    hxide.exe build [release]    build it
    hxide.exe test               build and run its tests
    hxide.exe --help             everything else

To run it from anywhere, add this folder to your PATH. Keep the folder whole: hxide.exe
finds its toolchain next to it.

What's here:

    hxide.exe             hxide itself
    include\hxtest.h      the unit-test header for projects that don't use hxci
    toolchain\            llvm-mingw for x64: clang, clang++, ld.lld, ar, lldb-dap, clangd,
                          the MinGW-w64 headers and libraries (UCRT), and the Python that
                          lldb runs its scripts in. hxide puts toolchain\bin first in PATH,
                          so it uses these. A project's cc = or HXIDE_CC still picks another
                          compiler. clang also builds for microcontrollers: Cortex-M with
                          --target=arm-none-eabi -mcpu=cortex-m7 (and -mfpu, -mfloat-abi), with
                          newlib-nano and libgcc from toolchain\lib\clang-runtimes\arm-none-eabi, and RISC-V
                          with --target=riscv32-unknown-elf (no C library or runtime for it here
                          yet). hxide.exe import cubemx turns an STM32CubeMX project (its CMake
                          output) into a project, a target per core.
    examples\             a small product in two variants: examples\thermostat\TUTORIAL.md
                          goes through it (open the folder: hxide.exe ide --project
                          examples\thermostat)
    LICENSES\             the licenses of everything above: see LICENSES\THIRD_PARTY.md

Needs: Windows 10 or 11, x64, and OpenGL for the window (every graphics driver has it).
Programs built here run on Windows 10 and 11 as they are.

C++ programs use libc++.dll and libunwind.dll from toolchain\bin, which hxide puts in PATH
when it runs them. To hand one out on its own, add  ldflags = -static  to its project file.

Not here yet, compared with Linux: file and folder names outside your Windows code page.

Source: https://github.com/MicrogarbageLabs/hxide
