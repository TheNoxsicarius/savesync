CC     ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700
INC     = -I../core/include -I../platform_switch1/shared
SHARED  = ../platform_switch1/shared/prefs.c $(wildcard ../core/src/*.c)
BINS    = build/savesync-eden build/savesync-steam
PLUGINS = build/plugins/silksong
PREFIX ?= $(HOME)/.local

all: $(BINS) $(PLUGINS)

build/savesync-eden: main.c eden.c eden.h $(SHARED)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) main.c eden.c $(SHARED) -o $@

build/savesync-steam: steam.c $(SHARED)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) steam.c $(SHARED) -o $@

build/plugins/%: plugins/%.c
	@mkdir -p build/plugins
	$(CC) $(CFLAGS) $< -o $@

test: all
	bash test/e2e.sh
	bash test/steam.sh
	bash test/silksong.sh

install: $(BINS) $(PLUGINS)
	install -Dm755 build/savesync-eden $(DESTDIR)$(PREFIX)/bin/savesync-eden
	install -Dm755 build/savesync-steam $(DESTDIR)$(PREFIX)/bin/savesync-steam
	install -Dm755 -t $(DESTDIR)$(PREFIX)/lib/savesync/plugins $(PLUGINS)

clean:
	rm -rf build

.PHONY: all test install clean
