CC      ?= gcc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Wpedantic -D_POSIX_C_SOURCE=200809L -Iinclude
SRC      = src/sha256.c src/manifest.c src/fsutil.c src/engine.c src/transport_http.c
BUILD    = build

all: $(BUILD)/test_core $(BUILD)/ss_cli

$(BUILD)/test_core: $(SRC) tests/test_core.c include/savesync.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRC) tests/test_core.c -o $@

$(BUILD)/ss_cli: $(SRC) tools/ss_cli.c include/savesync.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRC) tools/ss_cli.c -o $@

test: $(BUILD)/test_core
	./$(BUILD)/test_core

# same tests under AddressSanitizer + UBSan (catches leaks/overflows)
asan:
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
	    $(SRC) tests/test_core.c -o $(BUILD)/test_core_asan
	./$(BUILD)/test_core_asan

clean:
	rm -rf $(BUILD)
