#!/usr/bin/env bash
# Verifies the three console Makefiles pick up the right sources, include paths and defines,
# using a fake devkitPro (no ARM compiler needed). Catches wiring mistakes like a missing -I.
set -u
cd "$(dirname "$0")/.."
FAKE=$(mktemp -d); WORK=$(mktemp -d); trap 'rm -rf "$FAKE" "$WORK"' EXIT
mkdir -p "$FAKE/libnx" "$FAKE/libounce"
cat > "$FAKE/libnx/switch_rules" <<'R'
export CC := gcc
export PORTLIBS := /nonexistent
export LIBNX := /nonexistent
%.o: %.c
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d $(CFLAGS) -c $< -o $@
R
cp "$FAKE/libnx/switch_rules" "$FAKE/libounce/switch2_rules"
cp -r core platform_switch1 platform_switch2 "$WORK/"
rm -rf "$WORK"/platform_switch*/build "$WORK"/platform_switch1/sysmodule/build

fails=0
check_one() { # label dir "expected sources" expect_NO_NS(0|1)
  local label=$1 dir=$2 expect=$3 nons=$4
  ( cd "$WORK/$dir" && DEVKITPRO=$FAKE make -k >/dev/null 2>"$WORK/err.txt"; true )
  local cmds; cmds=$( cd "$WORK/$dir" && DEVKITPRO=$FAKE make -k 2>&1 | grep -E '^gcc ' )
  local got; got=$(echo "$cmds" | grep -oE '[A-Za-z0-9_]+\.c ' | sort -u | tr -d ' ' | tr '\n' ' ')
  local ok=1
  [ "$got" == "$expect " ] || { echo "  FAIL $label: sources were [$got], expected [$expect]"; ok=0; }
  local first; first=$(echo "$cmds" | head -1)
  local found=0
  for inc in $(echo "$first" | tr ' ' '\n' | grep -E '^-I' | sed 's/^-I//'); do
    [ -f "$inc/savesync.h" ] && found=1
  done
  [ $found -eq 1 ] || { echo "  FAIL $label: savesync.h not reachable through any -I path"; ok=0; }
  if [ "$nons" == 1 ]; then echo "$first" | grep -q -- '-DSS_NO_NS' || { echo "  FAIL $label: -DSS_NO_NS missing"; ok=0; }
  else echo "$first" | grep -q -- '-DSS_NO_NS' && { echo "  FAIL $label: -DSS_NO_NS must not be set"; ok=0; }; fi
  if [ "$nons" != 1 ]; then echo "$first" | grep -q -- 'SS_CONSOLE_NAME' || { echo "  FAIL $label: SS_CONSOLE_NAME missing"; ok=0; }; fi
  echo "$first" | grep -q -- '-D__SWITCH__' || { echo "  FAIL $label: -D__SWITCH__ missing"; ok=0; }
  [ $ok -eq 1 ] && echo "  ok   $label" || fails=$((fails+1))
}
APP="app.c engine.c fsutil.c main.c manifest.c prefs.c settings_ui.c sha256.c transport_http.c"
check_one "Switch 1 app (libnx)"        platform_switch1            "$APP" 0
check_one "Switch 2 app (libounce)"     platform_switch2            "$APP" 0
check_one "Switch 1 background module"  platform_switch1/sysmodule  "app.c engine.c fsutil.c log.c manifest.c prefs.c sched.c sha256.c sysmain.c transport_http.c" 1
[ $fails -eq 0 ] && echo "all makefiles wired correctly" || echo "$fails makefile(s) mis-wired"
exit $fails
