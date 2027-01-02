#!/usr/bin/env bash
# Exercises source/app.c on a PC: real hub + real core + stubbed libnx.
set -u
cd "$(dirname "$0")/.."
HERE=$PWD
mkdir -p build
gcc -std=gnu99 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter \
    ${HOST_DEFS:-} -Itest/stub -Ishared -I../core/include \
    shared/app.c shared/prefs.c test/host_driver.c ../core/src/*.c -o build/host_driver || exit 1
DRV=$HERE/build/host_driver

T=$(mktemp -d); PORT=$((20000 + RANDOM % 20000)); TOKEN=tok
python3 ../hub/hub.py --root "$T/hub" --host 127.0.0.1 --port $PORT --token $TOKEN >"$T/hub.log" 2>&1 &
HUB=$!
trap 'kill $HUB 2>/dev/null; rm -rf "$T"' EXIT
for i in $(seq 50); do (echo >/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && break; sleep 0.1; done

fails=0
ok(){ echo "  ok   $1"; }; bad(){ echo "  FAIL $1"; fails=$((fails+1)); }
check(){ if eval "$2"; then ok "$1"; else bad "$1"; fi; }

mkconsole() { # dir device users mapping [auto] [extra config lines]
  mkdir -p "$T/$1/sd/config/savesync" "$T/$1/arch"
  ln -s "$T/$1/sd" "$T/$1/sdmc:"
  { echo "host = 127.0.0.1"; echo "port = $PORT"; echo "token = $TOKEN"; echo "device = $2"
    if [ "${5:-}" != auto ]; then echo "title = 0100AAAA00000000 GameA"; echo "title = 0100BBBB00000000 GameB"; fi
    [ -n "$4" ] && echo "user = $4"
    [ -n "${6:-}" ] && printf '%b\n' "$6"; true; } > "$T/$1/sd/config/savesync/config.ini"
  echo "$3" > "$T/$1/users"
}
run() { # console mode [extra env...]      (PASS=changes|title:<id> selects another pass)
  local c=$1 m=$2; shift 2
  ( cd "$T/$c" && env SS_STUB_ARCHIVES="$T/$c/arch" SS_STUB_USERS="$(cat users)" "$@" \
      "$DRV" sdmc:/config/savesync/config.ini "$m" "${PASS:-all}" 2>&1 )
}
hubkeys() { python3 - <<PY
import urllib.request
r=urllib.request.Request("http://127.0.0.1:$PORT/v1/titles",headers={"Authorization":"Bearer $TOKEN"})
print(urllib.request.urlopen(r).read().decode().strip().replace("\n"," | "))
PY
}
hubhash() { python3 - <<PY
import urllib.request,hashlib
r=urllib.request.Request("http://127.0.0.1:$PORT/v1/titles/0100AAAA00000000_alex/manifest?version=$1",headers={"Authorization":"Bearer $TOKEN"})
t=urllib.request.urlopen(r).read().decode()
print([l.split(' ',2)[0] for l in t.splitlines() if l.endswith(' slot0.dat')][0])
PY
}
sha(){ printf '%s' "$1" | sha256sum | cut -d' ' -f1; }
A1=$T/c1/arch/0100AAAA00000000_1; A2=$T/c2/arch/0100AAAA00000000_1

mkconsole c1 switch1-bedroom "Alex,Sam" "Alex|alex"
mkconsole c2 switch1-livingroom "Alexander,Bob" "Alexander|alex"
mkdir -p "$A1" "$A1/sub" "$T/c1/arch/0100AAAA00000000_2" "$A2"
printf 'c1-v1' > "$A1/slot0.dat"; printf 'meta1' > "$A1/sub/meta.bin"
printf 'SAM-PRIVATE' > "$T/c1/arch/0100AAAA00000000_2/slot0.dat"

echo "- c1 pushes Alex's save; Sam (unmapped) and GameB (no save) are left alone"
out=$(run c1 none); echo "$out" | sed 's/^/       /'
check "uploaded v1"                '[[ $out == *"uploaded -> v1 (2 file(s))"* ]]'
check "GameB skipped (no save)"    '[[ $out == *"GameB [Alex]: no save to sync"* ]]'
check "summary"                    '[[ $out == *"synced=1 unchanged=0 skipped=1 failed=0"* ]]'
check "hub has only alex key"      '[[ $(hubkeys) == "0100AAAA00000000_alex 1" ]]'
check "save: mount released"       '[ ! -e "$T/c1/save:" ] && [ ! -e "$A1.snap" ]'
check "local save untouched"       '[[ $(cat "$A1/slot0.dat") == c1-v1 ]]'

echo "- c2 (different nickname, mapped to same alias) pulls it"
out=$(run c2 none); echo "$out" | sed 's/^/       /'
check "downloaded v1"              '[[ $out == *"downloaded v1 (2 file(s))"* ]]'
check "files written into save"    '[[ $(cat "$A2/slot0.dat") == c1-v1 && $(cat "$A2/sub/meta.bin") == meta1 ]]'
check "save was committed"         '[[ $(wc -l < "$T/c2/arch/commits.log") -eq 1 ]]'
out=$(run c2 none)
check "second run: already in sync" '[[ $out == *"already in sync (v1)"* ]]'

echo "- conflict: user skips"
printf 'c1-edit' > "$A1/slot0.dat"; run c1 none >/dev/null
printf 'c2-edit' > "$A2/slot0.dat"
out=$(run c2 skip); echo "$out" | sed 's/^/       /'
check "asked once"                 '[[ $out == *"asks=1"* ]]'
check "skipped, save untouched"    '[[ $out == *"skipped: conflict left unresolved"* && $(cat "$A2/slot0.dat") == c2-edit ]]'

echo "- conflict: user takes hub's save"
out=$(run c2 pull); echo "$out" | sed 's/^/       /'
check "hub's version kept"         '[[ $out == *"hub'"'"'s version kept -> v2"* ]]'
check "save replaced"              '[[ $(cat "$A2/slot0.dat") == c1-edit ]]'
check "old save backed up"         'grep -rqs c2-edit "$T/c2/sd/switch/savesync/state"'

echo "- conflict: user keeps this console's save; other version stays in hub history"
printf 'c1-edit-2' > "$A1/slot0.dat"; run c1 none >/dev/null          # hub v3
printf 'c2-edit-2' > "$A2/slot0.dat"
out=$(run c2 push); echo "$out" | sed 's/^/       /'
check "kept this console's -> v4"  '[[ $out == *"this console'"'"'s version kept -> v4"* ]]'
check "v3 (c1's edit) still in hub history" '[[ $(hubhash 3) == $(sha c1-edit-2) ]]'
out=$(run c1 none); echo "$out" | sed 's/^/       /'
check "c1 pulls v4"                '[[ $out == *"downloaded v4"* && $(cat "$A1/slot0.dat") == c2-edit-2 ]]'

echo "- failed commit on the save: rolled back, retried later, never pushed over the hub"
printf 'c1-v5' > "$A1/slot0.dat"; run c1 none >/dev/null              # hub v5
out=$(run c2 none SS_STUB_FAIL_COMMIT=1); echo "$out" | sed 's/^/       /'
check "reported failure"           '[[ $out == *"FAILED"* && $out == *"failed=1"* ]]'
check "save rolled back"           '[[ $(cat "$A2/slot0.dat") == c2-edit-2 ]]'
out=$(run c2 none); echo "$out" | sed 's/^/       /'
check "retry downloads v5"         '[[ $out == *"downloaded v5"* && $(cat "$A2/slot0.dat") == c1-v5 ]]'
check "hub head is still v5 (no stale push)" '[[ $(hubkeys) == "0100AAAA00000000_alex 5" ]]'
out=$(run c2 none)
check "now in sync"                '[[ $out == *"already in sync (v5)"* ]]'

echo "- hub keeps real files; a hand edit there reaches the consoles"
live="$T/hub/saves/0100AAAA00000000_alex"
check "hub holds the save as plain files"  '[[ $(cat "$live/slot0.dat") == c1-v5 && -d "$T/hub/.store" ]]'
printf 'HAND-EDITED' > "$live/slot0.dat"; touch -d '1 minute ago' "$live/slot0.dat"
out=$(run c1 none); echo "$out" | sed 's/^/       /'
check "c1 pulls the hand edit as v6"       '[[ $out == *"downloaded v6"* && $(cat "$A1/slot0.dat") == HAND-EDITED ]]'
out=$(run c2 none)
check "c2 pulls it too"                    '[[ $out == *"downloaded v6"* && $(cat "$A2/slot0.dat") == HAND-EDITED ]]'
check "recorded as a hub-edit version"     'grep -q "^device hub-edit" "$T/hub/.store/titles/0100AAAA00000000_alex/history/6.txt"'
printf 'c1-after-edit' > "$A1/slot0.dat"; run c1 none >/dev/null
check "normal sync continues; hub files follow (v7)" '[[ $(cat "$live/slot0.dat") == c1-after-edit && $(hubkeys) == *"0100AAAA00000000_alex 7"* ]]'
check "old versions still exported as files" 'python3 ../hub/hub.py --root "$T/hub" --export 0100AAAA00000000_alex 5 "$T/exp" >/dev/null && [[ $(cat "$T/exp/slot0.dat") == c1-v5 ]]'

echo "- BACKGROUND PASSES (what the sysmodule runs): hub-change probe, per-title sync, skip memory"
# c2 is at v6; the hub is at v7 -> a cheap probe finds it and pulls only that title
hub_before=$(hubkeys)
out=$(PASS=changes run c2 none); echo "$out" | sed 's/^/       /'
check "probe pulls only what changed"       '[[ $out == *"Hub has newer data for 1 save(s)"* && $out == *"downloaded v7"* ]]'
check "c2 has the new content"              '[[ $(cat "$A2/slot0.dat") == c1-after-edit ]]'
out=$(PASS=changes run c2 none)
check "nothing changed -> silent, no sync"  '[[ $out != *"syncing"* && $out == *"synced=0 unchanged=0 skipped=0 failed=0"* ]]'

# a game closes on c1: sync just that title; unrelated titles are ignored
printf 'after-play' > "$A1/slot0.dat"
out=$(PASS=title:0100AAAA00000000 run c1 none); echo "$out" | sed 's/^/       /'
check "exit-sync uploads the played title"  '[[ $out == *"uploaded -> v8"* && $out == *"synced=1"* ]]'
out=$(PASS=title:0100FFFF00000000 run c1 none)
check "unlisted title is ignored"           '[[ $out == *"synced=0 unchanged=0 skipped=0 failed=0"* && $out != *"syncing"* ]]'
out=$(PASS=changes run c2 none)
check "other console picks it up"           '[[ $out == *"downloaded v8"* && $(cat "$A2/slot0.dat") == after-play ]]'

# conflicts in the background are left for the user, and not retried/logged every pass
printf 'c1-play-2' > "$A1/slot0.dat"; PASS=title:0100AAAA00000000 run c1 none >/dev/null    # hub v9
printf 'c2-play-2' > "$A2/slot0.dat"
out=$(PASS=changes+changes+title:0100AAAA00000000 run c2 none); echo "$out" | sed 's/^/       /'
check "conflict skipped, not resolved"      '[[ $(cat "$A2/slot0.dat") == c2-play-2 && $out == *"skipped: conflict left unresolved"* ]]'
check "2nd pass is silent (skip memory)"    '[[ $(echo "$out" | sed -n "/--next pass--/,/--next pass--/p" | grep -c syncing) -eq 0 ]]'
check "a game closing re-examines it"       '[[ $(echo "$out" | grep -c "syncing\.\.\.") -eq 2 ]]'
out=$(run c2 pull)
check "the interactive app still resolves it" '[[ $out == *"hub'"'"'s version kept"* && $(cat "$A2/slot0.dat") == c1-play-2 ]]'

echo "- 32-character nickname (no NUL terminator from the OS)"
mkconsole c3 switch1-test "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345" ""
mkdir -p "$T/c3/arch/0100AAAA00000000_1"; printf 'x' > "$T/c3/arch/0100AAAA00000000_1/slot0.dat"
out=$(run c3 none); echo "$out" | sed 's/^/       /'
check "synced under sanitized alias" '[[ $out == *"GameA [ABCDEFGHIJKLMNOPQRSTUVWXYZ012345]: syncing"* && $out == *"uploaded -> v1"* ]]'


echo "- AUTO-SCAN: no title= lines; finds saves itself, ignores BCAT/cache/system saves and unknown profiles"
mkconsole c4 switch1-auto "Alex" "" auto "exclude = 0100EEEE00000000 skip me"
for t in 0100CCCC00000000 0100DDDD00000000 0100EEEE00000000; do
  mkdir -p "$T/c4/arch/${t}_1"; printf "data-$t" > "$T/c4/arch/${t}_1/slot0.dat"
done
mkdir -p "$T/c4/arch/0100CCCC00000000_2"; printf 'STRANGER' > "$T/c4/arch/0100CCCC00000000_2/slot0.dat"   # profile not on console
out=$(run c4 none SS_STUB_NAMES="0100CCCC00000000=Game C"); echo "$out" | sed 's/^/       /'
check "found exactly the 2 eligible saves" '[[ $out == *"Found 2 save(s)"* ]]'
if [[ ${HOST_DEFS:-} == *SS_NO_NS* ]]; then   # sysmodule build: no name lookup, hex ids only
  check "no-name-lookup build shows hex ids" '[[ $out == *"0100CCCC00000000 [Alex]: syncing"* ]]'
else
  check "uses the installed-title name"      '[[ $out == *"Game C [Alex]: syncing"* ]]'
fi
check "falls back to hex id without a name" '[[ $out == *"0100DDDD00000000 [Alex]: syncing"* ]]'
check "both uploaded"                      '[[ $out == *"synced=2 unchanged=0 skipped=0 failed=0"* ]]'
keys=$(hubkeys)
check "hub has C and D"                    '[[ $keys == *"0100CCCC00000000_alex 1"* && $keys == *"0100DDDD00000000_alex 1"* ]]'
check "excluded title not synced"          '[[ $keys != *EEEE* ]]'
check "decoy BCAT/cache saves not synced"  '[[ $keys != *DEC* ]]'
check "other profile's save not synced"    '[[ $keys != *"CCCC00000000_2"* && $keys != *STRANGER* ]]'
check "work copies removed from SD"        '[ -z "$(ls -A "$T/c4/sd/switch/savesync/work" 2>/dev/null)" ]'

echo "- scan failure is explained, with the raw code and the way out"
out=$(run c4 none SS_STUB_SCANFAIL=1)
check "reports code and suggests title= lines" '[[ $out == *"Could not scan the console'"'"'s saves (0x6A802)"* && $out == *"title = <16-digit id>"* ]]'

echo "- AUTO-SCAN on a second console: pulls what it has a save slot for"
mkconsole c5 switch1-auto2 "Alex" "" auto ""
mkdir -p "$T/c5/arch/0100DDDD00000000_1"                          # launched once: empty save exists
out=$(run c5 none); echo "$out" | sed 's/^/       /'
check "pulled the title it has a save for" '[[ $out == *"Found 1 save(s)"* && $out == *"downloaded v1"* ]]'
check "content arrived"                    '[[ $(cat "$T/c5/arch/0100DDDD00000000_1/slot0.dat") == data-0100DDDD00000000 ]]'
check "title without a local save is not discovered (known limit)" '[ ! -e "$T/c5/arch/0100CCCC00000000_1" ]'

echo "- settings helpers: profiles, games (with names), connection test"
out=$(PASS=profiles run c4 none)
check "lists console profiles"            '[[ $out == *"PROFILE Alex"* ]]'
out=$(PASS=games run c4 none SS_STUB_NAMES="0100CCCC00000000=Game C")
echo "$out" | grep -E "^GAME" | sed 's/^/       /'
if [[ ${HOST_DEFS:-} == *SS_NO_NS* ]]; then   # sysmodule build: hex ids only
  check "lists each game once (hex ids)"   '[[ $(echo "$out" | grep -c "^GAME 0100CCCC") -eq 1 && $out == *"GAME 0100CCCC00000000 0100CCCC00000000"* ]]'
else
  check "lists each game once, with names"  '[[ $out == *"GAME 0100CCCC00000000 Game C"* && $(echo "$out" | grep -c "^GAME 0100CCCC") -eq 1 ]]'
  check "falls back to hex without a name"  '[[ $out == *"GAME 0100DDDD00000000 0100DDDD00000000"* ]]'
fi
check "BCAT/cache decoys are not games"   '[[ $out != *DEC0DEC* ]]'
out=$(PASS=games run c4 none SS_STUB_SCANFAIL=1)
check "scan failure reports the code"     '[[ $out == *"GAMES-ERR 0x6A802"* ]]'
out=$(PASS=testconn=127.0.0.1:$PORT:$TOKEN run c4 none)
check "connection ok"                     '[[ $out == *"rc=0 Connected. The hub has"* ]]'
out=$(PASS=testconn=127.0.0.1:$PORT:WRONG run c4 none)
check "wrong token is named as such"      '[[ $out == *"rc=-1"* && $out == *"rejected the token"* ]]'
out=$(PASS=testconn=127.0.0.1:1:x run c4 none)
check "unreachable hub is named as such"  '[[ $out == *"rc=-1 Can'"'"'t reach 127.0.0.1:1"* ]]'
mkconsole c7 switch1-badtoken "Alex" "" auto ""
sed -i 's/^token = .*/token = WRONG/' "$T/c7/sd/config/savesync/config.ini"
mkdir -p "$T/c7/arch/0100CCCC00000000_1" "$T/c7/arch/0100DDDD00000000_1"
printf x > "$T/c7/arch/0100CCCC00000000_1/slot0.dat"; printf y > "$T/c7/arch/0100DDDD00000000_1/slot0.dat"
out=$(PASS=changes run c7 none)
check "hub probe with a bad token says so"   '[[ $out == *"Hub check failed: hub rejected the token"* ]]'
out=$(run c7 none)
check "full pass stops after the first rejection, not once per game" '[[ $(echo "$out" | grep -c "token rejected - stopping") -eq 1 && $out == *"failed=1"* ]]'

echo "- background probe on a console that lacks saves for most hub titles"
out=$(PASS=changes+changes run c5 none); echo "$out" | sed 's/^/       /'
check "no-save titles logged once only"     '[[ $(echo "$out" | grep -c "no save to sync") -eq 2 ]]'

echo "- profile names differing only in case still share one key"
mkconsole c6 switch1-case "ALEX" "" auto ""
mkdir -p "$T/c6/arch/0100DDDD00000000_1"
out=$(run c6 none)
check "ALEX on c6 matches alex/Alex elsewhere (pulled, not a new key)" '[[ $out == *"downloaded v1"* && $(hubkeys) != *ALEX* ]]'

echo "- allowlist still works when title= lines exist (explicit list wins over scanning)"
out=$(run c1 none)
check "listed titles only"                 '[[ $out == *"Syncing the 2 title(s) listed in the config"* ]]'

echo "- a game launching mid-pass stops it before the next save"
out=$(run c1 none SS_STOP_AFTER=1)
check "stops after one save and asks to retry" '[[ $out == *"stopping the pass"* && $out == *"retry=1"* && $(grep -c "syncing\.\.\." <<<"$out") -eq 1 ]]'

echo "- bad config is reported, not crashed on"
sed -i '/^host/d' "$T/c1/sd/config/savesync/config.ini"
out=$(run c1 none); rc=$?
check "missing host reported"      '[[ $out == *"host is required"* ]]'

echo "- a download bigger than the save journal is committed in parts"
mkconsole c8 switch1-big "Alex" "" auto ""; mkconsole c9 switch1-big2 "Alex" "" auto ""
B8=$T/c8/arch/0100ABAB00000000_1; B9=$T/c9/arch/0100ABAB00000000_1
mkdir -p "$B8/rp" "$B9"
for i in $(seq 8); do head -c 300000 /dev/urandom >"$B8/rp/$i.dat"; done
run c8 none >/dev/null
out=$(run c9 none SS_STUB_JOURNAL=700000); echo "$out" | sed 's/^/       /'
check "large save downloads"           '[[ $out == *"downloaded v1 (8 file(s))"* ]]'
check "all of it arrived"              'diff -r "$B8" "$B9" >/dev/null'

echo; [ $fails -eq 0 ] && echo "switch1 host test: all passed" || echo "switch1 host test: $fails FAILED"
exit $fails
