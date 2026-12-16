CC      ?= gcc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

CFLAGS  ?= -O2 -g
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -Wno-unused-parameter -MMD -MP -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
CFLAGS  += $(shell $(PKG_CONFIG) --cflags sdl3 wayland-client)
CFLAGS  += -Isrc -Ibuild/proto

LDFLAGS += $(shell $(PKG_CONFIG) --libs sdl3 wayland-client) -lm

TARGET   := deskarium
PREFIX   ?= /usr/local
MANDIR   ?= $(PREFIX)/share/man
PROTO_DIR := build/proto
OBJ_DIR   := build/obj

XDG_SHELL_XML := /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
LAYER_SHELL_XML := protocols/wlr-layer-shell-unstable-v1.xml

PROTO_HDRS := \
	$(PROTO_DIR)/xdg-shell-client-protocol.h \
	$(PROTO_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h

PROTO_SRCS := \
	$(PROTO_DIR)/xdg-shell-protocol.c \
	$(PROTO_DIR)/wlr-layer-shell-unstable-v1-protocol.c

CORE_SRCS := \
	src/util.c \
	src/brightness.c \
	src/sysenv.c \
	src/light.c \
	src/sim_core.c \
	src/sim_env.c \
	src/sim_flora.c \
	src/sim_fauna.c \
	src/state.c \
	src/render.c

SRCS := \
	src/main.c \
	$(CORE_SRCS) \
	src/backends.c \
	src/backend_sdl.c \
	src/backend_wayland.c

CORE_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(CORE_SRCS))
OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SRCS)) \
        $(patsubst $(PROTO_DIR)/%.c,$(OBJ_DIR)/%.o,$(PROTO_SRCS))
DEPS := $(OBJS:.o=.d)

TEST_CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE -Isrc -Itests

.PHONY: all clean install uninstall run wallpaper test check check-asan test-eco

all: $(TARGET)

$(PROTO_DIR) $(OBJ_DIR):
	@mkdir -p $@

$(PROTO_DIR)/xdg-shell-client-protocol.h: $(XDG_SHELL_XML) | $(PROTO_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTO_DIR)/xdg-shell-protocol.c: $(XDG_SHELL_XML) | $(PROTO_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(PROTO_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h: $(LAYER_SHELL_XML) | $(PROTO_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTO_DIR)/wlr-layer-shell-unstable-v1-protocol.c: $(LAYER_SHELL_XML) | $(PROTO_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(OBJ_DIR)/%.o: src/%.c $(PROTO_HDRS) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ_DIR)/%.o: $(PROTO_DIR)/%.c $(PROTO_HDRS) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -Wno-pedantic -c $< -o $@

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)

run: $(TARGET)
	./$(TARGET)

wallpaper: $(TARGET)
	./$(TARGET) --wallpaper

test: $(TARGET)
	./$(TARGET) --headless-sim 86400 --seed 42

build/test_suite: tests/test_suite.c tests/test_framework.h $(CORE_OBJS) | $(OBJ_DIR)
	$(CC) -O2 -g $(TEST_CFLAGS) tests/test_suite.c $(CORE_OBJS) -o $@ -lm

build/test_suite_asan: tests/test_suite.c tests/test_framework.h $(CORE_SRCS) | $(OBJ_DIR)
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(TEST_CFLAGS) tests/test_suite.c $(CORE_SRCS) -o $@ -lm

build/test_eco: tests/test_eco.c tests/test_framework.h $(CORE_OBJS) | $(OBJ_DIR)
	$(CC) -O2 -g $(TEST_CFLAGS) tests/test_eco.c $(CORE_OBJS) -o $@ -lm

check: $(TARGET) build/test_suite
	./build/test_suite
	sh tests/test_cli.sh ./$(TARGET)

check-asan: build/test_suite_asan
	./build/test_suite_asan

test-eco: build/test_eco
	./build/test_eco

install: $(TARGET) docs/$(TARGET).1
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 docs/$(TARGET).1 $(DESTDIR)$(MANDIR)/man1/$(TARGET).1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET) $(DESTDIR)$(MANDIR)/man1/$(TARGET).1

clean:
	rm -rf build $(TARGET)

-include $(DEPS)
