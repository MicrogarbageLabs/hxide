#!/bin/sh
# tools/release.sh LLVM-TARBALL PYTHON-TARBALL LLVM-MINGW-ZIP [VERSION] -- hxide's self-contained Linux release:
#
#   hxide-VERSION-linux-x86_64/
#     hxide                     hxide itself (release build)
#     include/hxtest.h          the unit-test header projects without hxci use
#     toolchain/bin/            clang, clang++, ld.lld, llvm-ar (as ar), llvm-strip (as strip),
#                               lldb-dap and lldb-server, clangd; clang.cfg points clang at:
#     toolchain/lib/            liblldb and what it loads (Python 3.14 and its standard library,
#                               ncurses), and clang's headers and sanitizer runtimes
#     toolchain/sysroot/        glibc's headers, startup files and libraries to link against,
#                               Linux's headers, and GCC's runtime and libstdc++ (from this machine)
#     toolchain/mingw/          MinGW-w64 for x64, so clang builds Windows programs too: run as
#                               x86_64-w64-mingw32-gcc (or -clang, -g++), it reads
#                               x86_64-w64-windows-gnu.cfg, which points it here
#     examples/                 hxide's examples, which build with the above alone
#                               (toolchain/lib/clang-runtimes: newlib-nano and libgcc for Cortex-M
#                               microcontrollers, from Ubuntu's ARM packages: see cortex-m-runtimes.sh)
#     LICENSES/                 each component's license, and THIRD_PARTY.md naming them
#     README.txt
#
# and the same as a .tar.xz beside it, in dist/release-pkg/. LLVM-TARBALL is an official
# LLVM release for Linux x64 (LLVM-X.Y.Z-Linux-X64.tar.zst or .tar.xz from
# github.com/llvm/llvm-project/releases). PYTHON-TARBALL is the Python that release's liblldb
# was built against, from python-build-standalone (cpython-3.X.Y+DATE-x86_64-unknown-linux-gnu-
# install_only_stripped.tar.gz from github.com/astral-sh/python-build-standalone/releases).
# LLVM-MINGW-ZIP is llvm-mingw's release on the same LLVM version (llvm-mingw-DATE-ucrt-x86_64.zip
# from github.com/mstorsjo/llvm-mingw/releases): its MinGW-w64 headers and libraries, and
# compiler-rt for Windows, are what the Windows target takes from it.
# The sysroot is copied from this machine's packages
# (libc6-dev, linux-libc-dev, libgcc-N-dev, libstdc++-N-dev), so programs built with the
# release need this machine's glibc version or newer.
set -eu
[ $# -ge 3 ] || { echo "usage: tools/release.sh LLVM-TARBALL PYTHON-TARBALL LLVM-MINGW-ZIP [VERSION]" >&2; exit 2; }
LLVM_TAR=$(realpath "$1")
PY_TAR=$(realpath "$2")
MINGW_ZIP=$(realpath "$3")
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
VER=${4:-$(git describe --tags --always --dirty)}
NAME=hxide-$VER-linux-x86_64
PKG=$REPO/dist/release-pkg
OUT=$PKG/$NAME
TC=$OUT/toolchain
SR=$TC/sysroot
MA=x86_64-linux-gnu

rm -rf "$OUT" "$PKG/$NAME.tar.xz"
mkdir -p "$TC/bin" "$TC/lib" "$SR" "$OUT/include" "$OUT/LICENSES"

# ---- hxide ---------------------------------------------------------------------------------
make -s
build/boot/hxide build release -t linux >/dev/null
cp dist/linux/release/hxide "$OUT/hxide"
strip "$OUT/hxide"
cp include/hxtest.h "$OUT/include/"

# ---- LLVM: what hxide uses, out of the official release --------------------------------------
X=$(mktemp -d "$PKG/llvm-XXXXXX")
trap 'rm -rf "$X"' EXIT
unpack() {   # LLVM's .tar.zst needs zstd's long window
    case "$LLVM_TAR" in *.zst) zstd -dc --long=31 "$LLVM_TAR" ;; *) xz -dc "$LLVM_TAR" ;; esac
}
TOP=$(basename "$LLVM_TAR" | sed 's/\.tar\..*//')
LV=$(echo "$TOP" | sed 's/^LLVM-\([0-9]*\)\..*/\1/')
unpack | tar -xf - -C "$X" --wildcards \
    "$TOP/bin/clang-$LV" "$TOP/bin/lld" "$TOP/bin/llvm-ar" "$TOP/bin/llvm-objcopy" \
    "$TOP/bin/lldb-dap" "$TOP/bin/lldb-server" "$TOP/bin/clangd" \
    "$TOP/lib/liblldb.so*" "$TOP/lib/clang/$LV/include" "$TOP/lib/clang/$LV/lib/x86_64-unknown-linux-gnu" \
    "$TOP/lib/clang/$LV/share" "$TOP/lib/python3*/site-packages/lldb"
L=$X/$TOP
cp -a "$L/bin/clang-$LV" "$L/bin/lld" "$L/bin/llvm-ar" "$L/bin/llvm-objcopy" \
      "$L/bin/lldb-dap" "$L/bin/lldb-server" "$L/bin/clangd" "$TC/bin/"
(cd "$TC/bin" && ln -s "clang-$LV" clang && ln -s "clang-$LV" clang++ && ln -s "clang-$LV" cc &&
    ln -s lld ld.lld && ln -s llvm-ar ar && ln -s llvm-ar llvm-ranlib && ln -s llvm-ar ranlib &&
    ln -s llvm-objcopy llvm-strip && ln -s llvm-objcopy strip)
cp -a "$L"/lib/liblldb.so* "$TC/lib/"
# LLVM's release isn't stripped: clang alone is 280 MB with its symbols
for f in "$TC"/bin/clang-$LV "$TC"/bin/lld "$TC"/bin/llvm-ar "$TC"/bin/llvm-objcopy "$TC"/bin/lldb-dap \
         "$TC"/bin/lldb-server "$TC"/bin/clangd "$TC"/lib/liblldb.so.*.*.*; do
    "$TC/bin/llvm-objcopy" --strip-all "$f" 2>/dev/null || "$TC/bin/llvm-objcopy" --strip-unneeded "$f"
done
mkdir -p "$TC/lib/clang/$LV/lib"
cp -a "$L/lib/clang/$LV/include" "$TC/lib/clang/$LV/"
[ -d "$L/lib/clang/$LV/share" ] && cp -a "$L/lib/clang/$LV/share" "$TC/lib/clang/$LV/"
# the runtimes: builtins, crtbegin/end, and the sanitizers hxide's configs use
RT=$L/lib/clang/$LV/lib/x86_64-unknown-linux-gnu
mkdir -p "$TC/lib/clang/$LV/lib/x86_64-unknown-linux-gnu"
for f in "$RT"/*; do
    case "$(basename "$f")" in
        libclang_rt.builtins*|clang_rt.crt*|libclang_rt.asan*|libclang_rt.ubsan*|libclang_rt.tsan*|\
        libclang_rt.lsan*|libclang_rt.msan*|libclang_rt.profile*|libclang_rt.fuzzer*|*.syms)
            cp -a "$f" "$TC/lib/clang/$LV/lib/x86_64-unknown-linux-gnu/" ;;
    esac
done
# liblldb starts Python when it starts: the Python it was built against, beside it in lib/,
# where Python finds its standard library from lldb-dap's place (bin/../lib/python3.N/os.py)
PYV=$(ls -d "$L"/lib/python3* | sed 's|.*/python||')
mkdir -p "$X/py" && tar -xzf "$PY_TAR" -C "$X/py"
P=$X/py/python
[ -f "$P/lib/libpython$PYV.so.1.0" ] || { echo "release.sh: $PY_TAR isn't Python $PYV, which liblldb needs" >&2; exit 1; }
cp -a "$P/lib/libpython$PYV.so.1.0" "$TC/lib/"
cp -a "$P/lib/python$PYV" "$TC/lib/"
(cd "$TC/lib/python$PYV" && rm -rf test idlelib tkinter turtledemo ensurepip pydoc_data \
    config-$PYV-* site-packages/* lib-dynload/_tkinter* lib-dynload/_test* lib-dynload/xx*)
cp -a "$L/lib/python$PYV/site-packages/lldb" "$TC/lib/python$PYV/site-packages/"
# ncurses, for lldb's own terminal UI: not every system has the non-wide libraries
for f in libncurses.so.6 libtinfo.so.6 libpanel.so.6 libform.so.6; do cp -L "/lib/$MA/$f" "$TC/lib/"; done

# clang finds its sysroot and lld through a config file beside it (any name it's run by)
for d in clang clang++ cc; do
    printf -- '--sysroot=<CFGDIR>/../sysroot\n-fuse-ld=lld\n' > "$TC/bin/$d.cfg"
done

# ---- Windows programs: MinGW-w64 for x64, from llvm-mingw on the same LLVM ------------------------
unzip -q "$MINGW_ZIP" -d "$X/mingw"
MW=$(ls -d "$X"/mingw/llvm-mingw-*)
[ -d "$MW/lib/clang/$LV" ] || { echo "release.sh: $MINGW_ZIP isn't LLVM $LV (it has $(ls "$MW/lib/clang"))" >&2; exit 1; }
mkdir -p "$TC/mingw" "$TC/lib/clang/$LV/lib/windows"
cp -a "$MW/include" "$MW/x86_64-w64-mingw32" "$TC/mingw/"
cp -a "$MW"/lib/clang/$LV/lib/windows/*x86_64* "$TC/lib/clang/$LV/lib/windows/"
printf -- '--target=x86_64-w64-mingw32\n--sysroot=<CFGDIR>/../mingw\n-rtlib=compiler-rt\n-unwindlib=libunwind\n-stdlib=libc++\n-fuse-ld=lld\n' \
    > "$TC/bin/x86_64-w64-windows-gnu.cfg"           # read after clang.cfg, so its --sysroot wins
(cd "$TC/bin" && for n in gcc g++ clang clang++ cc c++; do ln -s "clang-$LV" "x86_64-w64-mingw32-$n"; done &&
    ln -s llvm-ar x86_64-w64-mingw32-ar && ln -s llvm-ar x86_64-w64-mingw32-ranlib &&
    ln -s llvm-objcopy x86_64-w64-mingw32-strip && ln -s llvm-objcopy x86_64-w64-mingw32-objcopy)

# ---- the examples ----------------------------------------------------------------------------------
git archive HEAD examples | tar -x -C "$OUT"

# ---- the sysroot: glibc, Linux's headers, GCC's runtime and libstdc++ --------------------------
GCCV=$(ls /usr/lib/gcc/$MA | sort -V | tail -1)
pkgs="libc6-dev libcrypt-dev linux-libc-dev libgcc-$GCCV-dev libstdc++-$GCCV-dev"
for p in $pkgs; do dpkg -s "$p" >/dev/null 2>&1 || { echo "release.sh: $p isn't installed (apt install $p)" >&2; exit 1; }; done
copy() {   # copy one path into the sysroot, keeping links as links
    [ -e "$1" ] || [ -L "$1" ] || return 0
    mkdir -p "$SR$(dirname "$1")"
    cp -a "$1" "$SR$1"
}
for p in $pkgs; do
    dpkg -L "$p" | while read -r f; do
        case "$f" in /usr/share/*|*/sotruss-lib.so|*/libgomp.spec|*/libitm.spec) continue ;; esac
        [ -d "$f" ] && [ ! -L "$f" ] && continue
        copy "$f"
    done
done
# what the link-time scripts and links point at: libc.so.6 and the rest, by absolute path
for f in libc.so.6 libm.so.6 libmvec.so.1 libanl.so.1 libresolv.so.2 libthread_db.so.1 \
         libBrokenLocale.so.1 libc_malloc_debug.so.0 libnss_compat.so.2 libnss_hesiod.so.2 \
         libcrypt.so.1 libgcc_s.so.1 libstdc++.so.6 libpthread.so.0 libdl.so.2 librt.so.1 libutil.so.1; do
    for d in /lib/$MA /usr/lib/$MA; do
        if [ -e "$d/$f" ]; then
            real=$(readlink -f "$d/$f")
            mkdir -p "$SR/usr/lib/$MA"
            cp -L "$d/$f" "$SR/usr/lib/$MA/$f"
            [ "$(basename "$real")" != "$f" ] && cp -n "$real" "$SR/usr/lib/$MA/" 2>/dev/null || true
            break
        fi
    done
done
mkdir -p "$SR/lib64" && cp -L /lib64/ld-linux-x86-64.so.2 "$SR/lib64/"
ln -sfn usr/lib "$SR/lib"     # /lib/x86_64-linux-gnu/... in the scripts, inside the sysroot
# GCC's own include/ and the plugin links aren't needed: clang brings its own headers
rm -rf "$SR/usr/lib/gcc/$MA/$GCCV/include" "$SR/usr/lib/gcc/$MA/$GCCV/plugin"
find "$SR" -xtype l -delete   # links to what isn't in the sysroot (gcc's lto plugin, ...)

# ---- Cortex-M microcontrollers: newlib-nano and libgcc for clang ---------------------------------
CM=$("$REPO/tools/release/cortex-m-runtimes.sh" "$TC" "$OUT/LICENSES")
ARMGCC=${CM% *}; NEWLIB=${CM#* }

# ---- licenses ------------------------------------------------------------------------------------
LIC=$OUT/LICENSES
for f in "$REPO"/tools/release/llvm/*.TXT; do cp "$f" "$LIC/LLVM-$(basename "$f")"; done
cp /usr/share/doc/libc6/copyright "$LIC/glibc-copyright.txt"
cp /usr/share/doc/libcrypt-dev/copyright "$LIC/libxcrypt-copyright.txt"
cp /usr/share/doc/linux-libc-dev/copyright "$LIC/linux-headers-copyright.txt"
cp /usr/share/doc/libgcc-s1/copyright "$LIC/gcc-runtime-copyright.txt"
cp "$P/lib/python$PYV/LICENSE.txt" "$LIC/python-LICENSE.txt"
cp /usr/share/doc/libncurses6/copyright "$LIC/ncurses-copyright.txt"
for f in "$MW"/x86_64-w64-mingw32/share/mingw32/COPYING*; do cp "$f" "$LIC/mingw-w64-$(basename "$f" .txt).txt"; done
cp "$REPO/tools/release/llvm-mingw-LICENSE.txt" "$LIC/llvm-mingw-LICENSE.txt"
for l in GPL-2 GPL-3 LGPL-2.1 Apache-2.0; do cp "/usr/share/common-licenses/$l" "$LIC/$l.txt"; done
[ -f "$REPO/LICENSE" ] && cp "$REPO/LICENSE" "$LIC/hxide-LICENSE.txt"
glibc=$(dpkg-query -W -f='${Version}' libc6)
linux=$(dpkg-query -W -f='${Version}' linux-libc-dev)
gccv=$(dpkg-query -W -f='${Version}' "libgcc-$GCCV-dev")
sed -e "s/@LLVM@/$(echo "$TOP" | sed 's/^LLVM-\([0-9.]*\)-.*/\1/')/g" -e "s/@GLIBC@/$glibc/g" \
    -e "s/@LINUX@/$linux/g" -e "s/@GCC@/$gccv/g" -e "s/@PYTHON@/$(basename "$PY_TAR" | sed 's/^cpython-\([^-]*\)-.*/\1/')/g" \
    -e "s/@MINGW@/$(basename "$MW" | sed 's/^llvm-mingw-\([0-9]*\)-.*/\1/')/g" \
    -e "s/@NCURSES@/$(dpkg-query -W -f='${Version}' libncurses6)/g" -e "s/@XCRYPT@/$(dpkg-query -W -f='${Version}' libcrypt-dev)/g" \
    -e "s/@ARMGCC@/$ARMGCC/g" -e "s/@NEWLIB@/$NEWLIB/g" \
    "$REPO/tools/release/THIRD_PARTY.md" > "$LIC/THIRD_PARTY.md"
sed -e "s/@VER@/$VER/g" -e "s/@GLIBC@/$(echo "$glibc" | cut -d- -f1)/g" "$REPO/tools/release/README.txt" > "$OUT/README.txt"

# ---- the archive -----------------------------------------------------------------------------------
(cd "$PKG" && tar -cf - "$NAME" | xz -T0 -9 > "$NAME.tar.xz")
du -sh "$OUT" | sed 's/\t.*/ unpacked/'
ls -la "$PKG/$NAME.tar.xz" | awk '{ printf "%s: %.0f MB\n", $NF, $5 / 1048576 }'
