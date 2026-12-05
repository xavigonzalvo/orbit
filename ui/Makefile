CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

.PHONY: all clean
all: orbit-ui

orbit-ui: main.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f orbit-ui
