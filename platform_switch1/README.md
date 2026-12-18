# SaveSync for Switch 1 (homebrew NRO)

Syncs this console's saves with your SaveSync hub (`../hub/hub.py`).
This is the **interactive** app: open it, pick *Sync now* (or change settings), close it. It is also where you resolve conflicts.
The automatic background version lives in `sysmodule/` and reuses `shared/app.c` unchanged (see its README).

## Install
1. Build (needs devkitPro with `switch-dev`, or Docker):
   ```
   cd platform_switch1
   make                       # produces savesync.nro
   # or: docker run --rm -v "$PWD/..":/work -w /work/platform_switch1 devkitpro/devkita64 make
   ```
2. Copy `savesync.nro` to `/switch/savesync/savesync.nro` on the SD card (or `/switch/savesync.nro`).
3. Start the hub on a PC/NAS (see `../hub/README.md`).
4. Launch the app and open **Settings** to enter the hub address, token and a name for this console. No config file to
   write by hand; `config.example.ini` is only a reference for the file the app creates.

## Using the menus
Starting the app now opens a **home menu** (it no longer syncs the moment it launches):

- **Sync now**: runs a sync and shows progress. Conflicts ask you what to do.
- **Settings**: everything that used to need a hand-edited `config.ini`: hub address, port and token, this console's name,
  conflict handling, backups kept, which profiles and games sync, and the background module's timing.
  It also has **Test connection**, which checks the hub with the values on screen before you save.
- **Quit**.

Buttons are labelled with their Nintendo names: **(A)** confirms and **(B)** goes back, **(X)**/**(Y)** are the extra
actions shown at the bottom of each screen, **(L)**/**(R)** page through long lists, **(+)** saves, and the **D-Pad** or
left stick moves and changes values (hold it to repeat). Text is typed on the **Nintendo on-screen keyboard**
(a number pad for the port and numeric values). Saving rewrites `config.ini` in place and keeps your comments;
the background module picks the changes up by itself.

The very first time, open Settings, fill in the hub address and a name for this console (every console needs a different
one), use Test connection, then (+) to save. You never need to touch `config.ini` by hand unless you want to.

Limits of a text console: it can't draw the actual button icons, so buttons appear as `(A)`, `(B)`, ... and non-English
characters in game or profile names show as `?` (syncing itself is unaffected).

## What a sync does
Close the game completely (a game suspended in the background still holds its save open),
open hbmenu, run SaveSync. It scans the console for every per-profile save and, for each one:
1. mounts the save, mirrors it to `/switch/savesync/work/<key>` on the SD card;
2. syncs with the hub (push, pull, or ask you what to do on a conflict);
3. if a pull happened: writes the changed files back into the save **and commits it**.

On a conflict you get: **A** take the hub's save (yours is backed up first), **Y** keep this
console's save (the hub keeps the other in its history), **B** skip for now.

Backups of overwritten saves: `/switch/savesync/state/<key>/backups/` (newest 3 by default).

## Which saves get synced
- **Default: everything.** The app lists the console's save archives itself, keeps only per-profile
  account saves (BCAT, cache, device and system saves are ignored) and only for profiles it is set to
  sync. Game names come from the installed-title data, falling back to the hex ID.
- `exclude = <title id>` skips a game. If you add any `title = <id>` line, scanning is off and ONLY
  those games sync. Use the **base game** ID (usually ends in `000`), not an update (`800`).
- Profiles: without `user=` lines every profile syncs under its nickname, case-insensitive
  ("Alex" matches "alex"). Add `user = Nickname|shared` lines when nicknames differ between consoles;
  then only the listed profiles sync.
- **A console can only receive a save for a game that already has a save slot there.** Launch the game once
  (to the point it creates its save) before expecting a download. Creating the slot automatically is not implemented.
- First run on a console that already has saves for the same games as the hub raises a conflict prompt
  per game. With many games, set `policy = hub` (take the hub's, local backed up) or `policy = local` for that first run.

## Safety properties
- Nothing in the save is touched until every downloaded file is hash-verified.
- Save write-back is all-or-nothing: if any write or the commit fails, the save is not committed
  (so it rolls back on unmount) and the pull is redone next run. It is never mistaken for a local
  edit and pushed over the hub.
- A profile with an empty save never overwrites the hub.
- The working copy of each save on the SD card is deleted after every title, so no plaintext mirror of your saves stays behind (only the rolling backups of saves that were overwritten).
- `exclude=`/`title=` and `user=` limit what is touched.

## What was tested, and what was NOT
Tested on a PC (`bash test/host_test.sh`): the full app logic (`shared/app.c`) against the real hub and
core, with a **stub standing in for libnx** that fakes accounts and a journaled save archive. It covers
push, pull, differing nicknames mapped to one alias, conflict skip/take-hub/keep-mine, failed commit and
rollback, a 32-character nickname with no NUL, unmapped profiles, and bad config.

**Not tested: anything on a real Switch, and the real libnx build.** `main.c` and `app.c` were written
against libnx from memory and only syntax-checked against my stub, which means a mismatch with the real
headers would show up as compile errors. Likeliest places to look if `make` complains:
- `fsOpenSaveDataFileSystem` / `FsSaveDataAttribute` field names (`fs.h`)
- NEW: `fsOpenSaveDataInfoReader` / `fsSaveDataInfoReaderRead` / `FsSaveDataInfo` (`.save_data_type`, `.uid`,
  `.application_id`), and `nsGetApplicationControlData` / `NsApplicationControlData.nacp.lang[i].name` (`ns.h`, `nacp.h`)
- `accountGetProfile` / `accountProfileGet` / `AccountProfileBase.nickname` (`account.h`)
- the `Nifm*` and `Pad*` names in `main.c`
- `SO_RCVTIMEO` / `getaddrinfo` availability in the socket layer (`../core/src/transport_http.c`)

Assumptions to verify on hardware:
- An uncommitted write to a save archive is discarded on unmount (this is how journaled saves behave;
  the stub emulates it). If your testing shows otherwise, the failed-commit safety story needs rework.
- "No save for this profile" is reported when opening fails with `0x7D402` (low 22 bits; Atmosphere adds
  extra high bits, e.g. `0x8207D402`). Hardware report: titles the user doesn't own returned exactly this,
  which fits "target not found". Any other open failure is reported as "game still running?".
- `rename()` inside a save archive works (the core writes via temp file + rename).

## Known limits
- Each run re-reads and re-hashes every save it finds. With many games or big saves this will be slow;
  `exclude=` the big ones, or use `title=` lines for just the games you care about.
- Saves are copied to `/switch/savesync/work/<key>` only while that title is being synced.
- Save archives with a non-zero save index (rare multi-slot saves) are not handled; only the main one syncs.
- The hub token travels in plain HTTP; use a trusted LAN/VPN.
- Rolling a save back can upset online-service games; list only titles you want synced.
- This app is manual; for automatic syncing install the background module in `sysmodule/`.
