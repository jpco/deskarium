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

SRCS := \
	src/main.c \
	src/brightness.c \
	src/sysenv.c \
	src/light.c \
	src/sim.c \
	src/state.c \
	src/render.c \
	src/backend_sdl.c \
	src/backend_wayland.c

OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SRCS)) \
        $(patsubst $(PROTO_DIR)/%.c,$(OBJ_DIR)/%.o,$(PROTO_SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean install uninstall run wallpaper test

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

install: $(TARGET) docs/$(TARGET).1
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 docs/$(TARGET).1 $(DESTDIR)$(MANDIR)/man1/$(TARGET).1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET) $(DESTDIR)$(MANDIR)/man1/$(TARGET).1

clean:
	rm -rf build $(TARGET)

-include $(DEPS)
