# crawl-cz — build on the device (Debian Bookworm arm64) or any aarch64 Linux.
VERSION ?= 1.1.0
CC      ?= gcc
CFLAGS  ?= -O2
VT      := third_party/libvterm
CPPFLAGS += $(XINC) -I$(VT)/include -DCZ_VERSION=\"$(VERSION)\"
# Hardening: stack protector, fortified libc calls, PIE, full RELRO.
HARDEN   := -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS  += -pie -Wl,-z,relro,-z,now
APP_SRCS := src/main.c src/fb.c src/input.c src/tiles.c
VT_SRCS  := $(wildcard $(VT)/src/*.c)
OBJS     := $(APP_SRCS:%.c=build/%.o) $(VT_SRCS:%.c=build/%.o)
BIN      := build/crawl-cz

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) $(OBJS) -o $@ -lutil -ldl

build/src/%.o: src/%.c src/fb.h src/input.h src/tiles.h src/fonts.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(HARDEN) -std=c11 -Wall -Wextra -c $< -o $@

build/$(VT)/src/%.o: $(VT)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) -I$(VT)/include -I$(VT)/src $(CFLAGS) $(HARDEN) -std=c99 -w -c $< -o $@

deb: $(BIN)
	VERSION=$(VERSION) ./packaging/build-deb.sh

clean:
	rm -rf build

.PHONY: all deb clean
