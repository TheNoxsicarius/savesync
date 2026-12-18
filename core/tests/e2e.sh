#!/usr/bin/env bash
# End-to-end: real hub (Python) + real HTTP transport (C) + two simulated devices.
set -u
cd "$(dirname "$0")/../.."
CLI=core/build/ss_cli
ROOT=$(mktemp -d)
PORT=$((20000 + RANDOM % 20000))
TOKEN=testtoken
fails=0
ok()   { echo "  ok   $1"; }
bad()  { echo "  FAIL $1"; fails=$((fails+1)); }
check(){ if eval "$2"; then ok "$1"; else bad "$1"; fi; }

python3 hub/hub.py --root "$ROOT/hub" --host 127.0.0.1 --port $PORT --token $TOKEN >"$ROOT/hub.log" 2>&1 &
HUB=$!
trap 'kill $HUB 2>/dev/null; rm -rf "$ROOT"' EXIT
for i in $(seq 50); do (echo >/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && break; sleep 0.1; done

sync_dev() { # name policy
  $CLI 127.0.0.1 $PORT $TOKEN "$1" 0100E2E_alex "$ROOT/$1/work" "$ROOT/$1/state" "${2:-hub}"
}

echo "- wrong token is rejected"
mkdir -p "$ROOT/x/work"
out=$($CLI 127.0.0.1 $PORT wrong dev-x 0100E2E_alex "$ROOT/x/work" "$ROOT/x/state" 2>&1)
check "sync fails with bad token" '[[ $out == *"sync failed"* ]]'

echo "- console A pushes (incl. 24MB binary + path with spaces)"
mkdir -p "$ROOT/dev-a/work/sub dir"
head -c 24000000 /dev/urandom > "$ROOT/dev-a/work/big.sav"
printf 'slot data' > "$ROOT/dev-a/work/sub dir/file one.dat"
printf 'meta' > "$ROOT/dev-a/work/meta.bin"
out=$(sync_dev dev-a); echo "       $out"
check "A pushed 3 files as v1" '[[ $out == *"action=push"*"version=1"*"up=3"* ]]'

echo "- console B pulls identical bytes"
out=$(sync_dev dev-b); echo "       $out"
check "B pulled 3 files" '[[ $out == *"action=pull"*"down=3"* ]]'
check "big file identical" 'cmp -s "$ROOT/dev-a/work/big.sav" "$ROOT/dev-b/work/big.sav"'
check "spaced path identical" 'cmp -s "$ROOT/dev-a/work/sub dir/file one.dat" "$ROOT/dev-b/work/sub dir/file one.dat"'
out=$(sync_dev dev-b)
check "second B sync is a no-op" '[[ $out == *"action=nothing"* ]]'

echo "- B edits one small file; only that blob moves"
printf 'slot data v2' > "$ROOT/dev-b/work/sub dir/file one.dat"
out=$(sync_dev dev-b); echo "       $out"
check "B pushed v2 uploading 1 file" '[[ $out == *"action=push"*"version=2"*"up=1"* ]]'
out=$(sync_dev dev-a); echo "       $out"
check "A pulled 1 file" '[[ $out == *"action=pull"*"down=1"* ]]'
check "A has v2 content" '[[ $(cat "$ROOT/dev-a/work/sub dir/file one.dat") == "slot data v2" ]]'

echo "- offline conflict: hub-wins policy"
printf 'A-edit' > "$ROOT/dev-a/work/meta.bin"; sync_dev dev-a >/dev/null
printf 'B-edit' > "$ROOT/dev-b/work/meta.bin"
out=$(sync_dev dev-b hub); echo "       $out"
check "B conflict resolved by pulling" '[[ $out == *"action=conflict"*"winner=pull"*"backed_up=1"* ]]'
check "B now has A's edit"  '[[ $(cat "$ROOT/dev-b/work/meta.bin") == "A-edit" ]]'
check "B's edit kept in local backup" 'grep -rqs "B-edit" "$ROOT/dev-b/state/backups"'

echo "- hub history keeps every version"
for v in 1 2 3; do
  code=$(python3 - <<PY
import urllib.request
r=urllib.request.Request("http://127.0.0.1:$PORT/v1/titles/0100E2E_alex/manifest?version=$v",headers={"Authorization":"Bearer $TOKEN"})
print(urllib.request.urlopen(r).status)
PY
)
  check "hub has manifest v$v" '[[ $code == 200 ]]'
done

echo
[ $fails -eq 0 ] && echo "e2e: all passed" || echo "e2e: $fails FAILED"
exit $fails
