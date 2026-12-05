CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

.PHONY: all clean
all: orbit-ui

PKG_CONFIG ?= pkg-config
FONT_CFLAGS = $(shell $(PKG_CONFIG) --cflags freetype2)
FONT_LIBS = $(shell $(PKG_CONFIG) $(PKG_CONFIG_FLAGS) --libs freetype2)

sources = main.c desktop.c apps.c terminal.c font.c

orbit-ui: $(sources) desktop.h apps.h terminal.h keymap.h font.h
	$(CC) $(CPPFLAGS) $(FONT_CFLAGS) $(CFLAGS) -std=c11 $(LDFLAGS) -o $@ $(sources) $(FONT_LIBS) $(LDLIBS)

clean:
	rm -f orbit-ui
