#!/usr/bin/env bash
# Real hub + savesync-steam against a fake Proton prefix; ss_cli plays the Switch.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(cd .. && pwd); BIN=$PWD/build/savesync-steam
make -C "$ROOT/core" build/ss_cli >/dev/null
T=$(mktemp -d); HUB=
trap '[ -n "$HUB" ] && kill $HUB 2>/dev/null; rm -rf "$T"' EXIT
fail() { echo "FAIL: $1"; cat "$T"/out 2>/dev/null; exit 1; }
PORT=$((20000 + RANDOM % 20000))
SAVESYNC_TOKEN=tok python3 "$ROOT/hub/hub.py" --root "$T/hub" --port $PORT >"$T/hub.log" 2>&1 & HUB=$!
sleep 1
export HOME=$T/home; unset XDG_DATA_HOME XDG_CONFIG_HOME
KEY=0100D810170D0000_alex
# the game lives in a second Steam library, found through libraryfolders.vdf
SAVE="$T/lib two/steamapps/compatdata/1809540/pfx/drive_c/users/steamuser/AppData/LocalLow/RedCandleGames/NineSols"
mkdir -p "$SAVE/saveslot0" "$SAVE/Unity" "$HOME/.config/savesync" "$HOME/.local/share/Steam/steamapps"
printf '\t\t"path"\t\t"%s"\n' "$T/lib two" >"$HOME/.local/share/Steam/steamapps/libraryfolders.vdf"
printf 'host=127.0.0.1\nport=%s\ntoken=tok\ndevice=pc\nprofile=alex\n' $PORT >"$HOME/.config/savesync/steam.ini"
echo pc >"$SAVE/saveslot0/flags.sav"; echo log >"$SAVE/Unity/x"

steam() { "$BIN" "$@" >"$T/out" 2>&1; }
switch() { "$ROOT/core/build/ss_cli" 127.0.0.1 $PORT tok switch $KEY "$T/sw" "$T/swstate" "$@" >"$T/out" 2>&1; }

steam sync </dev/null && fail "must not create the hub entry"
mkdir -p "$T/sw/saveslot0"; echo switch >"$T/sw/saveslot0/flags.sav"; echo prefs >"$T/sw/PlayerPrefs"
switch || fail "switch upload"
steam sync </dev/null && fail "first sync with two saves is a conflict"
[ "$(cat "$SAVE/saveslot0/flags.sav")" = pc ] || fail "conflict changed nothing"

echo 'policy=hub' >>"$HOME/.config/savesync/steam.ini"
steam sync || fail "take hub"
[ "$(cat "$SAVE/saveslot0/flags.sav")" = switch ] || fail "PC got the Switch save"
[ ! -e "$SAVE/PlayerPrefs" ] && [ -e "$SAVE/Unity/x" ] || fail "only listed files touched"

echo pc-progress >"$SAVE/saveslot0/flags.sav"; mkdir "$SAVE/saveslot1"; echo two >"$SAVE/saveslot1/flags.sav"
steam sync || fail "upload"
switch || fail "switch download"
[ "$(cat "$T/sw/saveslot0/flags.sav")" = pc-progress ] && [ "$(cat "$T/sw/saveslot1/flags.sav")" = two ] || fail "switch got PC save"
[ "$(cat "$T/sw/PlayerPrefs")" = prefs ] || fail "PlayerPrefs preserved"
[ ! -e "$T/sw/Unity" ] || fail "PC extras stay local"

rm -r "$T/sw/saveslot1"; echo newprefs >"$T/sw/PlayerPrefs"; switch || fail "switch deletes a slot"
steam sync || fail "pull deletion"
[ ! -e "$SAVE/saveslot1/flags.sav" ] || fail "slot removed"
echo again >"$SAVE/saveslot0/flags.sav"; steam sync || fail "upload 2"
switch || fail "switch download 2"
[ "$(cat "$T/sw/PlayerPrefs")" = newprefs ] || fail "latest PlayerPrefs preserved"
# a second game from the games file: several patterns, files without a slot folder
G=$HOME/.config/savesync/steam-games.ini
OTHER="$T/lib two/steamapps/compatdata/42/pfx/drive_c/users/steamuser/Saved Games/Other"
mkdir -p "$OTHER" "$T/sw2"
echo pc >"$OTHER/Profile1.sav"; echo cfg >"$OTHER/settings.ini"
cp steam-games.ini "$G"
printf '\n[Other]\nappid = 42\nswitch = 0100000000000042\npath = Saved Games/Other\nfile = Wrong#.sav\nprocess = other.exe\n' >>"$G"
other() { "$ROOT/core/build/ss_cli" 127.0.0.1 $PORT tok switch 0100000000000042_alex "$T/sw2" "$T/swstate2" >"$T/out" 2>&1; }
echo sw >"$T/sw2/Profile1.sav"; echo sw >"$T/sw2/Profile1.v.sav"; other || fail "switch upload other"
steam sync && fail "patterns that match nothing on the Switch must stop"
grep -q "none of the" "$T/out" || fail "explains the pattern problem"
[ "$(cat "$OTHER/Profile1.sav")" = pc ] || fail "nothing changed"
sed -i 's/^file = Wrong#.sav$/file = Profile#.sav/' "$G"
steam sync || fail "sync other"
[ "$(cat "$OTHER/Profile1.sav")" = sw ] && [ ! -e "$OTHER/Profile1.v.sav" ] || fail "only matching files"
steam list || fail "list"
grep -q "keeps  Profile1.v.sav" "$T/out" || fail "list shows kept files"
# adding a pattern compares afresh instead of treating the new file as deleted
sed -i 's/^file = Profile#.sav$/&\nfile = Profile#.v.sav/' "$G"
echo changed >"$OTHER/Profile1.sav"
steam sync || fail "after pattern change"
grep -q "patterns changed" "$T/out" || fail "notices the change"
[ "$(cat "$OTHER/Profile1.v.sav")" = sw ] || fail "new pattern pulled (policy=hub)"
[ -e "$OTHER/settings.ini" ] || fail "other files left alone"
printf 'path = ../x\n' >>"$G"; steam sync && fail "rejects paths that climb out"
echo "steam e2e: all passed"
