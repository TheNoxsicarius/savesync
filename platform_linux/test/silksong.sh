#!/usr/bin/env bash
# Real hub + savesync-steam + the silksong plugin; ss_cli plays the Switch. PC files are made
# with openssl, so the plugin's AES is checked against an independent implementation.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(cd .. && pwd); BIN=$PWD/build/savesync-steam; PLUG=$PWD/build/plugins/silksong
make -C "$ROOT/core" build/ss_cli >/dev/null
T=$(mktemp -d); HUB=
trap '[ -n "$HUB" ] && kill $HUB 2>/dev/null; rm -rf "$T"' EXIT
fail() { echo "FAIL: $1"; cat "$T"/out 2>/dev/null; exit 1; }

cat >"$T/pc.py" <<'PY'
import base64, subprocess, sys
KEY = b"UKu52ePUBwetZ9wNX88o54dnfKRu0T1l".hex()
HEAD = bytes([0,1,0,0,0,255,255,255,255,1,0,0,0,0,0,0,0,6,1,0,0,0])
def wrap(d):
    e = subprocess.run(["openssl","enc","-aes-256-ecb","-K",KEY],input=d,capture_output=True,check=True).stdout
    s = base64.b64encode(e); n = len(s); v = bytearray()
    while n >= 128: v.append(n & 127 | 128); n >>= 7
    v.append(n); return HEAD + bytes(v) + s + b"\x0b"
data = open(sys.argv[2],"rb").read()
if sys.argv[1] == "restore":  # a restore point in Switch form -> PC form
    a = data.index(b'":"') + 3; b = data.index(b'"', a)
    data = data[:a] + base64.b64encode(wrap(base64.b64decode(data[a:b]))) + data[b:]
sys.stdout.buffer.write(wrap(data))
PY
json() { printf '{"playerData":{"version":"%s","RevisionBreak":%s,"geo":%s,"pad":"%s"}}' "$1" "$2" "$3" "$(head -c ${4:-40} /dev/zero | tr '\0' x)"; }
pc() { python3 "$T/pc.py" "$@"; }

# conversion on its own: every padding length, and both length-prefix sizes
for n in $(seq 0 16) 200 20000; do
    json 1.0.1 1 5 $n >"$T/j"; pc save "$T/j" >"$T/expect"
    "$PLUG" to-pc user1.dat "$T/j" "$T/got" && cmp -s "$T/got" "$T/expect" || fail "encrypt, size $n"
    "$PLUG" to-switch user1.dat "$T/expect" "$T/back" && cmp -s "$T/back" "$T/j" || fail "decrypt, size $n"
done
printf '{"data":"%s","n":1}' "$(base64 -w0 "$T/j")" >"$T/rp"; pc restore "$T/rp" >"$T/expect"
"$PLUG" to-pc r "$T/rp" "$T/got" && cmp -s "$T/got" "$T/expect" || fail "restore point to PC"
"$PLUG" to-switch r "$T/expect" "$T/back" && cmp -s "$T/back" "$T/rp" || fail "restore point to Switch"
head -c 100 "$T/expect" >"$T/bad"; rm "$T/got"
"$PLUG" to-switch r "$T/bad" "$T/got" 2>/dev/null && fail "accepted a truncated file"
[ ! -e "$T/got" ] || fail "wrote output for a bad file"

# end to end, with the native Linux build's folder
PORT=$((20000 + RANDOM % 20000))
SAVESYNC_TOKEN=tok python3 "$ROOT/hub/hub.py" --root "$T/hub" --port $PORT >"$T/hub.log" 2>&1 & HUB=$!
sleep 1
export HOME=$T/home; unset XDG_DATA_HOME XDG_CONFIG_HOME
KEY=010013C00E930000_alex
SAVE="$HOME/.config/unity3d/Team Cherry/Hollow Knight Silksong/76561190000000000"
mkdir -p "$SAVE" "$HOME/.config/savesync" "$T/sw/Restore_Points1"
printf 'host=127.0.0.1\nport=%s\ntoken=tok\ndevice=pc\nprofile=alex\n' $PORT >"$HOME/.config/savesync/steam.ini"
steam() { "$BIN" "$@" >"$T/out" 2>&1; }
switch() { "$ROOT/core/build/ss_cli" 127.0.0.1 $PORT tok switch $KEY "$T/sw" "$T/swstate" "$@" >"$T/out" 2>&1; }

json 1.0.100 5 1 >"$T/sw/user1.dat"; echo shared >"$T/sw/shared.dat"
printf '{"data":"%s","n":1}' "$(base64 -w0 "$T/sw/user1.dat")" >"$T/sw/Restore_Points1/a.dat"
switch || fail "switch upload"
json 1.0.100 5 2 >"$T/j"; pc save "$T/j" >"$SAVE/user1.dat"; cp "$SAVE/user1.dat" "$T/pc-original"
echo local >"$SAVE/shared.dat"
steam sync </dev/null && fail "first sync with two saves is a conflict"
cmp -s "$SAVE/user1.dat" "$T/pc-original" || fail "conflict changed the save"
echo 'policy=hub' >>"$HOME/.config/savesync/steam.ini"
steam sync || fail "take the hub's"
pc save "$T/sw/user1.dat" | cmp -s - "$SAVE/user1.dat" || fail "PC got the encrypted Switch save"
pc restore "$T/sw/Restore_Points1/a.dat" | cmp -s - "$SAVE/Restore_Points1/a.dat" || fail "restore point"
[ "$(cat "$SAVE/shared.dat")" = local ] || fail "shared.dat is left alone"
cmp -s "$HOME"/.local/share/savesync/steam/state/$KEY/pc-backups/*/user1.dat "$T/pc-original" || fail "PC-format backup"

# the PC game is newer: the upload is stamped with the Switch's version, the PC file is not
json 1.0.200 7 3 >"$T/j"; pc save "$T/j" >"$SAVE/user1.dat"; cp "$SAVE/user1.dat" "$T/pc-original"
printf '{"data":"%s","n":2}' "$(base64 -w0 "$T/j")" >"$T/rp"; pc restore "$T/rp" >"$SAVE/Restore_Points1/a.dat"
steam sync || fail "upload"
switch || fail "switch download"
json 1.0.100 5 3 | cmp -s - "$T/sw/user1.dat" || fail "Switch got a stamped plain save"
sed 's/.*"data":"\([^"]*\)".*/\1/' "$T/sw/Restore_Points1/a.dat" | base64 -d | cmp -s - "$T/sw/user1.dat" || fail "restore point stamped"
[ "$(cat "$T/sw/shared.dat")" = shared ] || fail "shared.dat kept on the hub"
steam sync || fail "sync again"
! grep -q ' v[0-9]' "$T/out" || fail "an untouched save must not sync again"
cmp -s "$SAVE/user1.dat" "$T/pc-original" || fail "PC file untouched"

# a new slot on the Switch must not rewrite the untouched (newer) slot on the PC
json 1.0.100 5 9 >"$T/sw/user2.dat"; switch || fail "switch adds a slot"
steam sync || fail "pull the new slot"
pc save "$T/sw/user2.dat" | cmp -s - "$SAVE/user2.dat" || fail "new slot"
cmp -s "$SAVE/user1.dat" "$T/pc-original" || fail "slot 1 was rewritten"

# an unencrypted restore point in the PC folder is uploaded as it is and left alone
printf '{"data":"%s","n":3}' "$(json 1.0.100 5 4 | base64 -w0)" >"$SAVE/Restore_Points1/plain.dat"
cp "$SAVE/Restore_Points1/plain.dat" "$T/plain"
steam sync || fail "upload an unencrypted restore point"
switch || fail "switch gets it"
cmp -s "$T/sw/Restore_Points1/plain.dat" "$T/plain" || fail "passed on unchanged"
cmp -s "$SAVE/Restore_Points1/plain.dat" "$T/plain" || fail "PC copy unchanged"

echo garbage >"$SAVE/user1.dat"
steam sync && fail "corrupt PC save must stop the sync"
grep -q "nothing was changed" "$T/out" || fail "explains the failure"
echo "silksong e2e: all passed"
