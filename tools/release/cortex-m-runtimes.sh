#!/bin/sh
# tools/release/cortex-m-runtimes.sh TOOLCHAIN-DIR LICENSES-DIR -- what the bundled clang needs to link
# programs for Cortex-M microcontrollers (CubeMX's, and any --target=arm-none-eabi -mcpu=cortex-mN project):
#
#   TOOLCHAIN-DIR/lib/clang-runtimes/arm-none-eabi/
#                               (not lib/clang-runtimes itself: that's where clang looks for every bare-metal
#                               target, RISC-V's too, which would then find only ARM's variants)
#     multilib.yaml             which variant a program's -mcpu, -mfpu and -mfloat-abi take (clang reads it)
#     include/                  newlib's headers, shared by every variant
#     thumb/v7e-m+dp/hard/lib/  ... one per variant: newlib-nano (as libc.a), libm, libnosys, libgcc and
#                               crt0.o (with crti.o and crtn.o in it, for newlib's _init)
#   TOOLCHAIN-DIR/bin/arm-unknown-none-eabi.cfg
#                               read by clang for --target=arm-none-eabi: those runtimes, lld, libgcc
#
# They're copied from this machine's Debian/Ubuntu packages gcc-arm-none-eabi and libnewlib-arm-none-eabi
# (the same libraries arm-none-eabi-gcc --specs=nano.specs links), stripped of debug information. The
# variants are GCC's for the Cortex-M profiles: v6-m (M0, M0+), v7-m (M3), v7e-m (M4, M7) with no FPU,
# single- or double-precision, soft or hard float, v8-m.base (M23) and v8-m.main (M33). The headers and
# libraries are target code, the same on Linux and Windows hosts.
set -eu
TC=$1; LIC=$2
for p in gcc-arm-none-eabi libnewlib-arm-none-eabi; do
    dpkg -s "$p" >/dev/null 2>&1 || { echo "cortex-m-runtimes.sh: $p isn't installed (apt install --no-install-recommends $p)" >&2; exit 1; }
done
GCCV=$(arm-none-eabi-gcc -dumpversion)
G=/usr/lib/gcc/arm-none-eabi/$GCCV
NL=/usr/lib/arm-none-eabi/newlib
[ -d "$NL" ] || NL=/usr/lib/arm-none-eabi/lib
R=$TC/lib/clang-runtimes/arm-none-eabi
rm -rf "$TC/lib/clang-runtimes"
mkdir -p "$R/include" "$TC/bin" "$LIC"

# the headers: newlib's, with newlib-nano's newlib.h (its configuration), without libstdc++'s
(cd /usr/include/newlib && tar -cf - --exclude=./c++ --exclude=./nano .) | tar -xf - -C "$R/include"
cp /usr/include/newlib/nano/newlib.h "$R/include/newlib.h"

# GCC's variant name: the triple clang computes for it, and the -mfpu and -mfloat-abi that tell them apart
VARIANTS='
v6-m/nofp            thumbv6m-unknown-none-eabi         none        -
v7-m/nofp            thumbv7m-unknown-none-eabi         none        -
v7e-m/nofp           thumbv7em-unknown-none-eabi        none        -
v7e-m+fp/softfp      thumbv7em-unknown-none-eabi        fpv4-sp-d16 softfp
v7e-m+fp/hard        thumbv7em-unknown-none-eabihf      fpv4-sp-d16 -
v7e-m+dp/softfp      thumbv7em-unknown-none-eabi        fpv5-d16    softfp
v7e-m+dp/hard        thumbv7em-unknown-none-eabihf      fpv5-d16    -
v8-m.base/nofp       thumbv8m.base-unknown-none-eabi    none        -
v8-m.main/nofp       thumbv8m.main-unknown-none-eabi    none        -
v8-m.main+fp/softfp  thumbv8m.main-unknown-none-eabi    fpv5-sp-d16 softfp
v8-m.main+fp/hard    thumbv8m.main-unknown-none-eabihf  fpv5-sp-d16 -
v8-m.main+dp/softfp  thumbv8m.main-unknown-none-eabi    fpv5-d16    softfp
v8-m.main+dp/hard    thumbv8m.main-unknown-none-eabihf  fpv5-d16    -
'
Y=$R/multilib.yaml
{
    echo "# Which runtimes a Cortex-M program links: clang picks the last variant whose flags it has."
    echo "MultilibVersion: 1.0"
    echo "Variants:"
} > "$Y"
echo "$VARIANTS" | while read -r v triple fpu abi; do
    [ -n "$v" ] || continue
    L=$NL/thumb/$v; GL=$G/thumb/$v
    [ -f "$L/libc_nano.a" ] && [ -f "$GL/libgcc.a" ] || { echo "cortex-m-runtimes.sh: no thumb/$v in the installed newlib or GCC" >&2; exit 1; }
    O=$R/thumb/$v/lib
    mkdir -p "$O"
    cp "$L/libc_nano.a" "$O/libc.a"
    cp "$L/libm.a" "$L/libnosys.a" "$O/"
    cp "$GL/libgcc.a" "$GL/crtbegin.o" "$GL/crtend.o" "$O/"
    arm-none-eabi-ld -r "$L/crt0.o" "$GL/crti.o" "$GL/crtn.o" -o "$O/crt0.o"    # _init's start and end, around nothing
    arm-none-eabi-ar rc "$O/libgcc_s.a"                                         # -rtlib=libgcc asks for it: empty
    arm-none-eabi-strip -g "$O"/*.a "$O"/*.o
    flags="--target=$triple, -mfpu=$fpu"
    [ "$abi" = - ] || flags="$flags, -mfloat-abi=$abi"
    printf -- '- Dir: thumb/%s\n  Flags: [%s]\n' "$v" "$flags" >> "$Y"
done
cat >> "$Y" <<'EOF'
Mappings:
# a Cortex-M7 with the single-precision FPU: the M4F's libraries
- Match: -mfpu=fpv5-sp-d16
  Flags: [-mfpu=fpv4-sp-d16]
EOF

# clang reads this for --target=arm-none-eabi (after clang.cfg, so its --sysroot wins)
printf -- '--sysroot=<CFGDIR>/../lib/clang-runtimes/arm-none-eabi\n-idirafter <CFGDIR>/../lib/clang-runtimes/arm-none-eabi/include\n-fuse-ld=lld\n-rtlib=libgcc\n-unwindlib=none\n' \
    > "$TC/bin/arm-unknown-none-eabi.cfg"

# their licenses: newlib's (BSD-style, several), and GCC's runtime (GPL 3 with the GCC Runtime Library Exception)
cp /usr/share/doc/libnewlib-arm-none-eabi/copyright "$LIC/newlib-copyright.txt"
cp /usr/share/doc/gcc-arm-none-eabi/copyright "$LIC/gcc-arm-none-eabi-copyright.txt"
cp /usr/share/common-licenses/GPL-3 "$LIC/GPL-3.txt"
echo "$GCCV $(dpkg -s libnewlib-arm-none-eabi | sed -n 's/^Version: //p')"
