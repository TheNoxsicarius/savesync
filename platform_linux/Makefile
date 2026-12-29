CC     ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700
INC     = -I../core/include -I../platform_switch1/shared
SHARED  = ../platform_switch1/shared/prefs.c $(wildcard ../core/src/*.c)
BINS    = build/savesync-eden build/savesync-steam
PREFIX ?= $(HOME)/.local

all: $(BINS)

build/savesync-eden: main.c eden.c eden.h $(SHARED)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) main.c eden.c $(SHARED) -o $@

build/savesync-steam: steam.c $(SHARED)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) steam.c $(SHARED) -o $@

test: $(BINS)
	bash test/e2e.sh
	bash test/steam.sh

install: $(BINS)
	install -Dm755 build/savesync-eden $(DESTDIR)$(PREFIX)/bin/savesync-eden
	install -Dm755 build/savesync-steam $(DESTDIR)$(PREFIX)/bin/savesync-steam

clean:
	rm -rf build

.PHONY: all test install clean
