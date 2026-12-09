# Bootstraps hxide with the system's C compiler. After that, hxide builds itself:
#     make && build/boot/hxide build
CC     ?= cc
CFLAGS ?= -O2 -g
WARN   := -std=c17 -Wall -Wextra -Wshadow
SRC    := src/main.c src/proj.c src/build.c src/test.c src/util.c

build/boot/hxide: $(SRC) src/*.h
	@mkdir -p build/boot
	$(CC) $(WARN) $(CFLAGS) $(SRC) -o $@

test: build/boot/hxide
	build/boot/hxide test
	tests/run.sh build/boot/hxide

clean:
	rm -rf build dist

.PHONY: test clean
