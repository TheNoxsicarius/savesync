# SaveSync hub

A small HTTP server that stores each game's save (per profile) and its version history. Python 3, standard library only.

## Run it

**Docker Compose** (recommended):
```bash
cd hub
cp .env.example .env      # set SAVESYNC_TOKEN; set UID/GID to the output of `id -u` / `id -g`
mkdir -p data             # create it yourself, or Docker makes it root-owned
docker compose up -d
```
**Plain Python:**
```bash
SAVESYNC_TOKEN=your-token python3 hub.py --root ./hub-data --port 8484
```
The hub refuses to start without a token (or `--no-auth`, for testing on a trusted network). The token must match the
one entered in each console's Settings exactly.

Other options: `--host`, `--max-blob-mb`, `--cert/--key` (TLS; the console app's built-in client doesn't speak TLS yet),
`--settle SEC`. See `python3 hub.py --help`.

**Check it works:** `curl -i -H "Authorization: Bearer your-token" http://localhost:8484/v1/titles` should return 200.
Without the header it should return 401. If a console can't connect, check that the port is open to your LAN.

## Where the saves live
```
data/                                      (the --root folder)
  saves/0100ABCD01234000_alex/slot0.dat    the CURRENT save as ordinary files: edit these
  .store/                                  internal version history: don't edit
```
The folder name is `<title id>_<profile shared name>`.

### Editing a save by hand
Change, add or delete files under `saves/<key>/`. The next time a console syncs that title (or you run `--import`), the
hub records your edit as a new version (device `hub-edit`) and consoles that haven't changed that save pull it.

- A file must sit untouched for 2 seconds (`--settle`) before it is recorded, so a half-saved file isn't imported.
- Deleting the folder, or every file in it, is **not** read as "delete the save": the hub restores it from history.
- If a console also changed the save since its last sync, that console gets the normal conflict prompt.
- Symlinks are ignored. Live files are independent copies, so editing them in place can't damage history.
- To seed a new game, create `saves/<TITLEID>_<alias>/` and put the files in it.

### Command-line tools
```bash
python3 hub.py --root DATA --import                   # record pending hand edits now
python3 hub.py --root DATA --versions KEY             # list stored versions of a title
python3 hub.py --root DATA --export KEY 5 ./old-v5    # an old version back as plain files
python3 hub.py --root DATA --gc 20                    # drop data not in the newest 20 versions of any title
```

## Docker notes
Run the container as your own user (`user:` in the compose file) so the files in `saves/` are editable by you. If it already ran as
root, `sudo chown -R $USER data`. Upgrading from an older hub is automatic: on first start `blobs/` and `titles/` move into `.store/`.

## Security
Plain HTTP with a shared token: fine on a home network or VPN, not for the open internet. Put a TLS reverse proxy in front
if you must expose it, and note the console client can't speak TLS yet.

## Wire format (for the curious)
Line-based text, no JSON: `GET /v1/titles`, `GET /v1/titles/<key>/manifest[?version=N]`, `POST /v1/titles/<key>/commit`
(409 on a stale base version, 422 listing missing blobs), `PUT|GET /v1/blobs/<sha256>`. The full description is the docstring at the top of `hub.py`.

## Tests
`python3 -m unittest test_hub` (from this folder), or `./run_all_tests.sh` from the repo root.
