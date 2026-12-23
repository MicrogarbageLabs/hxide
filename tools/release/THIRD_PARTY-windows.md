# Third-party software in this release

hxide itself is public domain, under CC0 1.0: `hxide-LICENSE.txt`.

hxide's Windows folder includes llvm-mingw, so that nothing else needs installing. Two things in it are changed. Its runtimes and wrappers for other Windows processors (ARM and 32-bit x86) and for Linux targets are left out, as are Python's tests and tkinter. And `toolchain/bin/clang-@LLVM@.exe` is built by hxide from LLVM's unmodified source, for x86, ARM, AArch64 and RISC-V, since llvm-mingw's clang has no RISC-V. It also has the C library and GCC's runtime for Cortex-M microcontrollers, from Ubuntu's packages, stripped of debug information. Each part stays under its own license, whose text is in this folder. Source for the Ubuntu packages: `apt source PACKAGE` or https://launchpad.net/ubuntu/+source/PACKAGE (newlib, gcc-arm-none-eabi).

| What | Where in the release | Version | From | License |
|---|---|---|---|---|
| llvm-mingw: the toolchain as a whole, and its scripts | `toolchain/` | @MINGW@ | https://github.com/mstorsjo/llvm-mingw | ISC license: `llvm-mingw-LICENSE.txt` |
| LLVM: clang, lld, llvm-ar, lldb (lldb-dap, liblldb), clangd, clang's headers, compiler-rt, libc++, libunwind | `toolchain/bin`, `toolchain/lib`, `toolchain/include` | LLVM @LLVM@ | https://github.com/llvm/llvm-project | Apache License 2.0 with LLVM Exceptions: `LLVM-LICENSE.txt` |
| MinGW-w64: Windows headers, the C runtime's import libraries and startup files, winpthreads | `toolchain/include`, `toolchain/x86_64-w64-mingw32` | (llvm-mingw @MINGW@) | https://www.mingw-w64.org/ | mostly public domain, and permissive licenses (ZPL, MIT-style, BSD): `mingw-w64-COPYING*.txt` |
| Python, which lldb runs its scripts in | `toolchain/python`, `toolchain/bin/libpython*.dll` | @PYTHON@ | https://www.python.org/ (built by llvm-mingw) | Python Software Foundation License 2, and what Python includes: `python-LICENSE.txt` |
| newlib-nano, the C library for Cortex-M microcontrollers, with its headers and libm and libnosys | `toolchain/lib/clang-runtimes/arm-none-eabi/` | @NEWLIB@ (Ubuntu's libnewlib-arm-none-eabi) | https://sourceware.org/newlib/ | BSD-style and other permissive licenses, file by file: `newlib-copyright.txt` |
| GCC's runtime for Cortex-M: libgcc, crti/crtn (linked into crt0.o) and crtbegin/crtend | `toolchain/lib/clang-runtimes/arm-none-eabi/thumb/*/lib/` | @ARMGCC@ (Ubuntu's gcc-arm-none-eabi) | https://gcc.gnu.org/ | GPL 3 with the GCC Runtime Library Exception, which lets programs built with them use any license: `gcc-arm-none-eabi-copyright.txt`, `GPL-3.txt` |
| GNU make, widl and gendef, which llvm-mingw includes | `toolchain/bin` | (llvm-mingw @MINGW@) | https://www.gnu.org/software/make/, https://www.mingw-w64.org/ | GPL 3 (make, gendef) and ZPL 2.1 (widl): `make-COPYING.txt`, `gendef-COPYING.txt`, `widl-COPYING.txt`. Their source is at the links. |

Programs you build with this release link the MinGW-w64 runtime and LLVM's runtimes; their licenses let your program use any license of your own.
