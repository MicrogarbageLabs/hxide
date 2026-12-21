# Bootstraps hxide with the system's C compiler. After that, hxide builds itself:
#     make && build/boot/hxide build
# hxui is a sibling checkout (../hxui), as hxui finds hxmix.
# On Windows (MSYS2's MinGW-w64 gcc) the same, as build/boot/hxide.exe; then:
#     build/boot/hxide.exe test release -t windows
CC     ?= cc
CFLAGS ?= -O2 -g
HXUI   ?= ../hxui
WARN   := -std=c99 -Wall -Wextra -Wshadow
INC    := -Isrc -Isrc/ui -Iinclude -I$(HXUI)/include -I$(HXUI)/src
ifeq ($(OS),Windows_NT)
EXE    := .exe
PLAT   := plat_win32.c
DEFS   := -D__USE_MINGW_ANSI_STDIO=1     # printf with C99's %zu and %lld
LIBS   := -static -lshell32 -lgdi32 -luser32 -lpthread -lm
else
PLAT   := plat_x11.c
LIBS   := -ldl -lpthread -lm
endif
SRC    := $(wildcard src/*.c src/ui/*.c) \
          $(addprefix $(HXUI)/src/,hxu_core.c hxu_record.c hxu_text.c hxu_path.c $(PLAT) gfx_gles2.c)

build/boot/hxide$(EXE): $(SRC) $(wildcard src/*.h src/ui/*.h) $(HXUI)/include/hxui.h
	@mkdir -p build/boot
	$(CC) $(WARN) $(CFLAGS) $(DEFS) $(INC) $(SRC) $(LIBS) -o $@

test: build/boot/hxide
	build/boot/hxide test
	tests/run.sh build/boot/hxide

clean:
	rm -rf build dist

.PHONY: test clean
