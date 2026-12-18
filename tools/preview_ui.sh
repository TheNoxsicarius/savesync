#!/usr/bin/env bash
# Shows every menu screen as it appears on the console (no Switch needed).
cd "$(dirname "$0")/../platform_switch1" || exit 1
gcc -std=gnu99 -O1 -Iui -Ishared -I../core/include shared/prefs.c ui/settings_ui.c test/preview_ui.c ../core/src/*.c -o /tmp/ss_preview && /tmp/ss_preview
