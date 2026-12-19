#!/bin/sh
# update.sh -- copies the parts of hxui and hxci this example builds with into lib/.
#
#   lib/update.sh                         from GitHub (needs git)
#   lib/update.sh ../hxui ../hxci         from checkouts you have (their committed files)
#
# Each copy gets a VERSION file naming the commit it came from. The libraries
# are public domain (CC0); their LICENSE files come along.
set -eu
LIB=$(cd "$(dirname "$0")" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# fetch NAME [CHECKOUT]: the committed tree of NAME into $TMP/NAME, its commit into $TMP/NAME.commit
fetch() {
    if [ -n "${2:-}" ]; then
        git -C "$2" rev-parse HEAD > "$TMP/$1.commit"
        mkdir "$TMP/$1"
        git -C "$2" archive HEAD | tar -x -C "$TMP/$1"
    else
        git clone -q --depth 1 "https://github.com/MicrogarbageLabs/$1.git" "$TMP/$1"
        git -C "$TMP/$1" rev-parse HEAD > "$TMP/$1.commit"
    fi
}

# copy NAME FILE...: those files of NAME, and nothing else, into lib/NAME
copy() {
    name=$1; shift
    rm -rf "${LIB:?}/$name"
    for f in "$@"; do
        mkdir -p "$LIB/$name/$(dirname "$f")"
        cp "$TMP/$name/$f" "$LIB/$name/$f"
    done
    echo "$name $(cat "$TMP/$name.commit")" > "$LIB/$name/VERSION"
    echo "lib/$name: $(cat "$TMP/$name.commit")"
}

fetch hxui "${1:-}"
fetch hxci "${2:-}"

# hxui: the core, text, paths, the recorder, and two platforms (X11 and Windows) with the GL renderer
copy hxui LICENSE README.md include/hxui.h \
    src/hxu_core.c src/hxu_record.c src/hxu_text.c src/hxu_path.c src/hxu_internal.h \
    src/gfx_gles2.c src/hxu_gl.h src/plat_x11.c src/hxu_dmabuf.h src/plat_win32.c \
    src/third_party/stb_truetype.h

# hxci: its one-header test harness (the hxci runner itself is optional: hxide runs these tests)
copy hxci LICENSE README.md include/hxtests.h
