#!/usr/bin/env bash
# Real hub + savesync-eden against a fake Eden data folder; ss_cli plays the Switch.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(cd .. && pwd); BIN=$PWD/build/savesync-eden
make -C "$ROOT/core" build/ss_cli >/dev/null
T=$(mktemp -d); HUB=
trap '[ -n "$HUB" ] && kill $HUB 2>/dev/null; rm -rf "$T"' EXIT
fail() { echo "FAIL: $1"; cat "$T"/out 2>/dev/null; exit 1; }
PORT=$((20000 + RANDOM % 20000))
SAVESYNC_TOKEN=tok python3 "$ROOT/hub/hub.py" --root "$T/hub" --port $PORT >"$T/hub.log" 2>&1 & HUB=$!
sleep 1

export HOME=$T/home; unset XDG_DATA_HOME XDG_CONFIG_HOME
DATA=$HOME/.local/share/eden
mkdir -p "$DATA/nand/system/save/8000000000000010/su/avators" "$HOME/.config/savesync"
python3 - "$DATA/nand/system/save/8000000000000010/su/avators/profiles.dat" <<'PY'
import sys
uuid = bytes(range(1, 17))
rec = uuid + uuid + bytes(8) + b'Eden'.ljust(32, b'\0') + bytes(128)
open(sys.argv[1], 'wb').write((bytes(16) + rec).ljust(0x650, b'\0'))
PY
UID_HEX=100F0E0D0C0B0A090807060504030201
RAW=0102030405060708090a0b0c0d0e0f10
TID=0100ABCD01234000
SAVE=$DATA/nand/user/save/0000000000000000/$UID_HEX/$TID
printf 'host=127.0.0.1\nport=%s\ntoken=tok\ndevice=linux-pc\nuser=Eden|alex\neden_process=ss-fake-eden\n' $PORT >"$HOME/.config/savesync/eden.ini"

eden() { "$BIN" "$@" >"$T/out" 2>&1; }
switch() { "$ROOT/core/build/ss_cli" 127.0.0.1 $PORT tok switch ${TID}_alex "$T/sw" "$T/swstate" "$@" >"$T/out" 2>&1; }

mkdir -p "$SAVE/sub"; echo one >"$SAVE/a.dat"; echo two >"$SAVE/sub/b.dat"; echo size >"$SAVE/.yuzu_save_size"
eden sync || fail "first upload"
switch || fail "switch pull"
[ "$(cat "$T/sw/sub/b.dat")" = two ] || fail "switch got the save"
[ ! -e "$T/sw/.yuzu_save_size" ] || fail "size file must not reach the hub"

echo three >"$T/sw/a.dat"; rm "$T/sw/sub/b.dat"; switch || fail "switch push"
eden sync || fail "eden pull"
[ "$(cat "$SAVE/a.dat")" = three ] && [ ! -e "$SAVE/sub/b.dat" ] || fail "eden has the new save"
[ "$(cat "$SAVE/.yuzu_save_size")" = size ] || fail "size file kept"
grep -q "backed up" "$T/out" || fail "backup made"
[ -z "$(find "$DATA" -name '*.sstmp*')" ] || fail "no leftovers"

# conflict without a terminal: nothing changes
echo switch-side >"$T/sw/a.dat"; switch || fail "switch push 2"
echo pc-side >"$SAVE/a.dat"
eden sync </dev/null && fail "conflict should exit non-zero"
[ "$(cat "$SAVE/a.dat")" = pc-side ] || fail "conflict left the save alone"
echo 'policy=hub' >>"$HOME/.config/savesync/eden.ini"
eden sync || fail "hub policy"
[ "$(cat "$SAVE/a.dat")" = switch-side ] || fail "hub won"

# nothing happens while Eden runs
# a real program with that process name: a renamed copy of sleep fails where coreutils is one multi-call binary
printf '#include <unistd.h>\nint main(void) { sleep(30); return 0; }\n' | ${CC:-cc} -x c - -o "$T/ss-fake-eden"
"$T/ss-fake-eden" & FAKE=$!
sleep 0.3
eden sync && fail "must refuse while Eden runs"
kill $FAKE

# interrupted swap is repaired
mv "$SAVE" "$SAVE.sstmp-old"
eden sync || fail "sync after interrupted swap"
[ "$(cat "$SAVE/a.dat")" = switch-side ] || fail "save restored"

# symlinked save folder stays a symlink
mv "$SAVE" "$T/elsewhere"; ln -s "$T/elsewhere" "$SAVE"
echo linked >"$T/sw/a.dat"; switch || fail "switch push 3"
eden sync || fail "pull into symlink"
[ -L "$SAVE" ] && [ "$(cat "$T/elsewhere/a.dat")" = linked ] || fail "symlink preserved"
rm "$SAVE"; mv "$T/elsewhere" "$SAVE"

# newer Eden layout takes priority when present
NEW=$DATA/nand/user/save/account/$RAW/$TID/0
mkdir -p "$NEW"
eden sync || fail "empty newer layout"
grep -q "folder is empty" "$T/out" || fail "says the folder is empty"
rm "$HOME/.local/share/savesync/eden/state/${TID}_alex/state.txt"
eden sync || fail "restore into newer layout"
[ "$(cat "$NEW/a.dat")" = linked ] || fail "newer layout received the save"
echo newer >"$NEW/a.dat"; eden sync || fail "upload from newer layout"
switch || fail "switch pull from newer layout"
[ "$(cat "$T/sw/a.dat")" = newer ] || fail "newer layout is the one synced"
# watch: uploads at start, then again after "Eden" closes
echo at-start >"$NEW/a.dat"; echo 'exit_delay=1' >>"$HOME/.config/savesync/eden.ini"
"$BIN" watch >"$T/out" 2>&1 & W=$!
sleep 1; switch || fail "pull after watch start"
[ "$(cat "$T/sw/a.dat")" = at-start ] || fail "watch synced at start"
"$T/ss-fake-eden" & FAKE=$!
sleep 3; echo after-play >"$NEW/a.dat"; kill $FAKE; sleep 5
kill $W; wait $W 2>/dev/null || true
switch || fail "pull after play"
[ "$(cat "$T/sw/a.dat")" = after-play ] || fail "watch synced after Eden closed"
eden list || fail "list"
grep -q "${TID}_alex" "$T/out" || fail "list shows the key"
echo "eden e2e: all passed"
