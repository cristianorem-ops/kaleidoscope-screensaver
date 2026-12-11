CC ?= gcc
CFLAGS ?= -O3 -Wall -Wextra -Wpedantic -std=c11
LDFLAGS ?= -lm

WAYLAND_SCANNER ?= wayland-scanner
PKG_CONFIG ?= pkg-config
XDG_SHELL_XML ?= /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
LAYER_SHELL_XML ?= protocols/wlr-layer-shell-unstable-v1.xml

WL_CFLAGS := $(shell $(PKG_CONFIG) --cflags wayland-client pangocairo cairo)
WL_LIBS := $(shell $(PKG_CONFIG) --libs wayland-client pangocairo cairo) -lm

CLI_BIN = kaleidoscope-screensaver
WL_BIN = kaleidoscope-wayland
LAUNCHER = omarchy-kaleidoscope-screensaver
PREFIX ?= $(HOME)/.local

GEN_HDRS = xdg-shell-client-protocol.h wlr-layer-shell-unstable-v1-client-protocol.h
GEN_SRCS = xdg-shell-client-protocol.c wlr-layer-shell-unstable-v1-client-protocol.c

.PHONY: all clean install uninstall

all: $(CLI_BIN) $(WL_BIN)

$(CLI_BIN): kaleidoscope.c kaleidoscope_core.h
	$(CC) $(CFLAGS) -o $@ kaleidoscope.c $(LDFLAGS)

xdg-shell-client-protocol.h: $(XDG_SHELL_XML)
	$(WAYLAND_SCANNER) client-header $< $@

xdg-shell-client-protocol.c: $(XDG_SHELL_XML)
	$(WAYLAND_SCANNER) private-code $< $@

wlr-layer-shell-unstable-v1-client-protocol.h: $(LAYER_SHELL_XML)
	$(WAYLAND_SCANNER) client-header $< $@

wlr-layer-shell-unstable-v1-client-protocol.c: $(LAYER_SHELL_XML)
	$(WAYLAND_SCANNER) private-code $< $@

$(WL_BIN): kaleidoscope_wayland.c kaleidoscope_core.h $(GEN_HDRS) $(GEN_SRCS)
	$(CC) $(CFLAGS) -I. $(WL_CFLAGS) -o $@ kaleidoscope_wayland.c $(GEN_SRCS) $(WL_LIBS)

install: all
	install -Dm755 $(CLI_BIN) $(PREFIX)/bin/$(CLI_BIN)
	install -Dm755 $(WL_BIN) $(PREFIX)/bin/$(WL_BIN)
	install -Dm755 $(LAUNCHER) $(PREFIX)/bin/$(LAUNCHER)

uninstall:
	rm -f $(PREFIX)/bin/$(CLI_BIN) $(PREFIX)/bin/$(WL_BIN) $(PREFIX)/bin/$(LAUNCHER)

clean:
	rm -f $(CLI_BIN) $(WL_BIN) $(GEN_HDRS) $(GEN_SRCS)
