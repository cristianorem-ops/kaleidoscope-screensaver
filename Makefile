CC ?= gcc
CFLAGS ?= -O3 -Wall -Wextra -Wpedantic -std=c11
LDFLAGS ?= -lm

BIN = kaleidoscope-screensaver
LAUNCHER = omarchy-kaleidoscope-screensaver
PREFIX ?= $(HOME)/.local

.PHONY: all clean install uninstall

all: $(BIN)

$(BIN): kaleidoscope.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: all
	install -Dm755 $(BIN) $(PREFIX)/bin/$(BIN)
	install -Dm755 $(LAUNCHER) $(PREFIX)/bin/$(LAUNCHER)

uninstall:
	rm -f $(PREFIX)/bin/$(BIN) $(PREFIX)/bin/$(LAUNCHER)

clean:
	rm -f $(BIN)
