# Bootstraps hxide with the system's C compiler. After that, hxide builds itself:
#     make && build/boot/hxide build
# hxui is a sibling checkout (../hxui), as hxui finds hxmix.
CC     ?= cc
CFLAGS ?= -O2 -g
HXUI   ?= ../hxui
WARN   := -std=c17 -Wall -Wextra -Wshadow
INC    := -Isrc -Isrc/ui -Iinclude -I$(HXUI)/include -I$(HXUI)/src
SRC    := $(wildcard src/*.c src/ui/*.c) \
          $(addprefix $(HXUI)/src/,hxu_core.c hxu_record.c hxu_text.c hxu_path.c plat_x11.c gfx_gles2.c)

build/boot/hxide: $(SRC) $(wildcard src/*.h src/ui/*.h) $(HXUI)/include/hxui.h
	@mkdir -p build/boot
	$(CC) $(WARN) $(CFLAGS) $(INC) $(SRC) -ldl -lpthread -lm -o $@

test: build/boot/hxide
	build/boot/hxide test
	tests/run.sh build/boot/hxide

clean:
	rm -rf build dist

.PHONY: test clean
