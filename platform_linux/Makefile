CC     ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -D_DEFAULT_SOURCE -D_XOPEN_SOURCE=700
INC     = -I../core/include -I../platform_switch1/shared
SRC     = main.c eden.c ../platform_switch1/shared/prefs.c $(wildcard ../core/src/*.c)
PREFIX ?= $(HOME)/.local

build/savesync-eden: $(SRC) eden.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) $(SRC) -o $@

test: build/savesync-eden
	bash test/e2e.sh

install: build/savesync-eden
	install -Dm755 build/savesync-eden $(DESTDIR)$(PREFIX)/bin/savesync-eden

clean:
	rm -rf build

.PHONY: test install clean
