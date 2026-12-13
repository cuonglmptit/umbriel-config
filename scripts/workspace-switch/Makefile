CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= $(HOME)/.local

all: ws-switch

ws-switch: ws-switch.c
	$(CC) $(CFLAGS) ws-switch.c -o ws-switch

install: ws-switch
	install -Dm755 ws-switch "$(PREFIX)/bin/ws-switch"

clean:
	rm -f ws-switch

.PHONY: all install clean
