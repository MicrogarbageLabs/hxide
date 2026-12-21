# Third-party software in this release

hxide itself is public domain, under CC0 1.0: `hxide-LICENSE.txt`.

hxide's release folder includes the software below so that nothing else needs installing. Nothing in it is changed, except that symbols are stripped from the LLVM programs and the parts hxide doesn't use are left out (Python's tests and tkinter, for one). Each one stays under its own license, whose text is in this folder.

| What | Where in the release | Version | From | License |
|---|---|---|---|---|
| LLVM: clang, lld, llvm-ar, llvm-objcopy, lldb (lldb-dap, lldb-server, liblldb), clangd, clang's headers, compiler-rt (builtins and sanitizer runtimes) | `toolchain/bin/`, `toolchain/lib/` | @LLVM@ | the LLVM project's official release, https://github.com/llvm/llvm-project/releases | Apache License 2.0 with LLVM Exceptions: `LLVM-*.TXT`. compiler-rt also carries the licenses in `LLVM-compiler-rt-LICENSE.TXT` |
| Python: libpython and its standard library, which lldb runs its scripting in | `toolchain/lib/libpython*`, `toolchain/lib/python3.*` | @PYTHON@ | python-build-standalone, https://github.com/astral-sh/python-build-standalone | Python Software Foundation License 2, and the licenses of what Python includes: `python-LICENSE.txt` |
| ncurses: libncurses, libtinfo, libpanel, libform, for lldb's terminal UI | `toolchain/lib/` | @NCURSES@ (Ubuntu's libncurses6) | https://invisible-island.net/ncurses/ | X11-style permissive license: `ncurses-copyright.txt` |
| MinGW-w64: Windows headers, the C runtime's import libraries and startup files, winpthreads, and LLVM's libc++, libunwind and compiler-rt built for Windows, so clang builds Windows programs | `toolchain/mingw/`, `toolchain/lib/clang/*/lib/windows/` | llvm-mingw @MINGW@ | https://github.com/mstorsjo/llvm-mingw, https://www.mingw-w64.org/ | MinGW-w64: mostly public domain, and permissive licenses (ZPL, MIT-style, BSD): `mingw-w64-COPYING*.txt`. LLVM's parts: Apache 2.0 with LLVM Exceptions, `LLVM-*.TXT`. llvm-mingw's own: ISC, `llvm-mingw-LICENSE.txt` |
| The GNU C Library (glibc): headers, startup files, and libraries to link against | `toolchain/sysroot/usr/include`, `toolchain/sysroot/usr/lib`, `toolchain/sysroot/lib64` | @GLIBC@ (Ubuntu's libc6, libc6-dev) | https://www.gnu.org/software/libc/, packaged by Ubuntu | GNU LGPL 2.1 or later, with exceptions for the startup files: `glibc-copyright.txt`, `LGPL-2.1.txt` |
| libxcrypt: crypt.h and libcrypt | `toolchain/sysroot` | @XCRYPT@ (Ubuntu's libcrypt-dev) | https://github.com/besser82/libxcrypt | GNU LGPL 2.1 or later: `libxcrypt-copyright.txt` |
| Linux's user-space API headers | `toolchain/sysroot/usr/include/linux`, `asm`, `asm-generic`, ... | @LINUX@ (Ubuntu's linux-libc-dev) | https://www.kernel.org/ | GPL 2 with the Linux syscall note, which places programs using them outside the GPL: `linux-headers-copyright.txt`, `GPL-2.txt` |
| GCC's runtime: libgcc, crtbegin/crtend, libgcc_s, libstdc++ and its headers | `toolchain/sysroot/usr/lib/gcc`, `toolchain/sysroot/usr/include/c++` | @GCC@ (Ubuntu's libgcc-dev, libstdc++-dev) | https://gcc.gnu.org/ | GPL 3 with the GCC Runtime Library Exception, which lets programs built with them use any license: `gcc-runtime-copyright.txt`, `GPL-3.txt` |

Source code for each is available from the projects above, and for the Ubuntu packages with `apt source PACKAGE` or from https://launchpad.net/ubuntu/+source/PACKAGE (glibc, libxcrypt, linux, gcc-13).

Programs you build with this release link these runtimes the same way they would with a system compiler: their exceptions mean your program's license is your own choice.
