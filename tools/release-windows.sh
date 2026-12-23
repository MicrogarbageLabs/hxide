#!/bin/sh
# tools/release-windows.sh LLVM-MINGW-ZIP CLANG-EXE [VERSION] -- hxide's self-contained Windows release:
#
#   hxide-VERSION-windows-x86_64/
#     hxide.exe                 hxide itself (release build, cross-compiled here with MinGW-w64)
#     include/hxtest.h          the unit-test header projects without hxci use
#     toolchain/                llvm-mingw for x86_64: clang, lld, ar, lldb-dap and clangd, the
#                               MinGW-w64 headers and libraries, and the Python lldb runs
#                               (and lib/clang-runtimes: newlib-nano and libgcc for Cortex-M, from this
#                               machine's gcc-arm-none-eabi and libnewlib-arm-none-eabi: cortex-m-runtimes.sh)
#     examples/                 hxide's examples, their variants made Windows programs
#     LICENSES/                 each component's license, and THIRD_PARTY.md naming them
#     README.txt
#
# and the same as a .zip beside it, in dist/release-pkg/. LLVM-MINGW-ZIP is llvm-mingw's
# Windows-hosted release (llvm-mingw-DATE-ucrt-x86_64.zip from
# github.com/mstorsjo/llvm-mingw/releases). CLANG-EXE is the clang-23.exe that
# tools/release/build-clang-windows.ps1 makes, which takes the place of llvm-mingw's: that one
# has no RISC-V, so it can't build MicrogarbageOS's guests. Needs x86_64-w64-mingw32-gcc (sudo apt install
# mingw-w64), unzip and zip.
set -eu
[ $# -ge 2 ] || { echo "usage: tools/release-windows.sh LLVM-MINGW-ZIP CLANG-EXE [VERSION]" >&2; exit 2; }
ZIP_IN=$(realpath "$1")
CLANG_IN=$(realpath "$2")
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
VER=${3:-$(git describe --tags --always --dirty)}
NAME=hxide-$VER-windows-x86_64
PKG=$REPO/dist/release-pkg
OUT=$PKG/$NAME
TC=$OUT/toolchain

rm -rf "$OUT" "$PKG/$NAME.zip"
mkdir -p "$TC" "$OUT/include" "$OUT/LICENSES"

# ---- hxide -----------------------------------------------------------------------------------
make -s
build/boot/hxide build release -t windows >/dev/null
cp dist/windows/release/hxide.exe "$OUT/"
x86_64-w64-mingw32-strip "$OUT/hxide.exe"
cp include/hxtest.h "$OUT/include/"

# ---- the examples, for Windows: the thermostat's variants become Windows programs ------------
git archive HEAD examples | tar -x -C "$OUT"
cp tools/release/thermostat-windows.hxproj "$OUT/examples/thermostat/thermostat.hxproj"
sed -i '1r tools/release/thermostat-windows-note.md' "$OUT/examples/thermostat/TUTORIAL.md"
sed -i 's/three variants (two Linux, one Windows)/two variants, built here as Windows programs/' "$OUT/examples/README.md"
rm -f "$OUT/examples/thermostat/lib/update.sh"                # a shell script, for checkouts

# ---- llvm-mingw, for x86_64 only ---------------------------------------------------------------
X=$(mktemp -d "$PKG/mingw-XXXXXX")
trap 'rm -rf "$X"' EXIT
unzip -q "$ZIP_IN" -d "$X"
M=$(ls -d "$X"/llvm-mingw-*)
TOP=$(basename "$M")
for d in aarch64-w64-mingw32 armv7-w64-mingw32 i686-w64-mingw32 busybox share/man; do rm -rf "${M:?}/$d"; done
rm -f "$M"/bin/aarch64-* "$M"/bin/armv7-* "$M"/bin/arm64ec-* "$M"/bin/i686-*
rm -rf "$M"/lib/clang/*/lib/linux                       # runtimes for Linux targets
for f in "$M"/lib/clang/*/lib/windows/*; do             # Windows runtimes for the other CPUs
    case "$(basename "$f")" in *aarch64*|*arm64*|*armv7*|*i386*|*i686*) rm -f "$f" ;; esac
done
rm -rf "$M"/python/lib/python3*/test "$M"/python/lib/python3*/idlelib "$M"/python/lib/python3*/tkinter \
       "$M"/python/lib/python3*/turtledemo "$M"/python/lib/python3*/ensurepip
cp -a "$M"/. "$TC/"

# ---- clang with RISC-V, in place of llvm-mingw's ---------------------------------------------------
# The same LLVM: it uses the headers in lib/clang/<major>. clang.exe, x86_64-w64-mingw32-gcc.exe and
# the rest are wrappers that start clang-<major>.exe, so this is the one file to change.
CLANG_OUT=$TC/bin/clang-$(ls "$M/lib/clang" | head -1).exe
[ -f "$CLANG_OUT" ] || { echo "release-windows.sh: no $(basename "$CLANG_OUT") in $TOP" >&2; exit 1; }
[ "$(basename "$CLANG_IN")" = "$(basename "$CLANG_OUT")" ] ||
    { echo "release-windows.sh: $TOP has $(basename "$CLANG_OUT"), not $(basename "$CLANG_IN")" >&2; exit 1; }
grep -q 'riscv32' "$CLANG_IN" || { echo "release-windows.sh: $CLANG_IN has no RISC-V" >&2; exit 1; }
cp "$CLANG_IN" "$CLANG_OUT"

# ---- Cortex-M microcontrollers: newlib-nano and libgcc for clang ---------------------------------
CM=$("$REPO/tools/release/cortex-m-runtimes.sh" "$TC" "$OUT/LICENSES")
ARMGCC=${CM% *}; NEWLIB=${CM#* }

# ---- licenses --------------------------------------------------------------------------------------
LIC=$OUT/LICENSES
cp "$REPO/tools/release/llvm-mingw-LICENSE.txt" "$LIC/llvm-mingw-LICENSE.txt"   # its own scripts and wrappers
cp "$M/LICENSE.TXT" "$LIC/LLVM-LICENSE.txt"
for f in "$M"/x86_64-w64-mingw32/share/mingw32/COPYING*; do cp "$f" "$LIC/mingw-w64-$(basename "$f" .txt).txt"; done
for d in "$M"/share/*/; do
    if [ -f "$d/COPYING.txt" ]; then cp "$d/COPYING.txt" "$LIC/$(basename "$d")-COPYING.txt"; fi
done
PYLIC=$(ls "$M"/python/lib/python3*/LICENSE.txt | head -1)
cp "$PYLIC" "$LIC/python-LICENSE.txt"
cp "$REPO/LICENSE" "$LIC/hxide-LICENSE.txt"
LLVMV=$(ls "$M/lib/clang" | head -1)
PYV=$(basename "$(dirname "$PYLIC")" | sed 's/python//')
MINGWV=$(echo "$TOP" | sed 's/^llvm-mingw-\([0-9]*\)-.*/\1/')
sed -e "s/@MINGW@/$MINGWV/g" -e "s/@LLVM@/$LLVMV/g" -e "s/@PYTHON@/$PYV/g" -e "s/@ARMGCC@/$ARMGCC/g" -e "s/@NEWLIB@/$NEWLIB/g" \
    "$REPO/tools/release/THIRD_PARTY-windows.md" > "$LIC/THIRD_PARTY.md"
sed -e "s/@VER@/$VER/g" "$REPO/tools/release/README-windows.txt" | sed 's/$/\r/' > "$OUT/README.txt"

# ---- the archive -------------------------------------------------------------------------------------
(cd "$PKG" && zip -qr -9 "$NAME.zip" "$NAME")
du -sh "$OUT" | sed 's/\t.*/ unpacked/'
ls -la "$PKG/$NAME.zip" | awk '{ printf "%s: %.0f MB\n", $NF, $5 / 1048576 }'
