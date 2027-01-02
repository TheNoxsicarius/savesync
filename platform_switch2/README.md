# SaveSync for Switch 2 (kaiHEN)

The interactive SaveSync app for a Switch 2 running kaiHEN. It is the **same source** as the Switch 1 app
(`../platform_switch1/source/main.c` + `../platform_switch1/shared/app.c` + `../core`), built against
libounce (libnx for Switch 2) instead of libnx. It talks to the **same hub** and uses the **same config format**.

The app and the [background plugin](#background-sync-plugin--ultrahand) have both been used on a real Switch 2,
including a Hades II save shared with a Switch 1 and Steam. Other combinations may behave differently.

## Switch 1 and Switch 2 saves
The app syncs every per-profile save archive on the console, whatever generation the game is. So:
- **Switch 1 games** (played on a Switch 1, or on a Switch 2 in backward-compatible mode) use their usual title ID.
  The same title ID on both consoles maps to the same hub key (`<title id>_<profile>`), so the two consoles share that save.
- **Switch 2 games** have their own title IDs and sync among Switch 2 consoles the same way.

Whether a Switch 1 save is *accepted* by the same game on a Switch 2 (or the other way round) depends on the game
and its save format. I could not verify this. Treat the first cross-console sync of each game as an experiment:
back it up first, use `policy = ask`, and consider a `title =` allowlist while testing. A Switch 2 Edition that
uses a different title ID than the Switch 1 version will simply be a separate save.

## Build
You need devkitPro with the Switch 2 devkit ([ouncebrew/ounce-devkit](https://github.com/ouncebrew/ounce-devkit)):
```
git clone https://github.com/ouncebrew/ounce-devkit && cd ounce-devkit && sh install.sh
cd /path/to/savesync/platform_switch2
make                # produces savesync.nro
```
or with the devkit's Docker image (see its README), from this folder: `docker run --rm -v "$PWD/..":/work -w /work/platform_switch2 ounce-devkit make`.

## Install and run
1. Copy `savesync.nro` to `/switch/savesync/savesync.nro` on the Switch 2's SD card (or `/switch/savesync.nro`).
2. Copy `config.example.ini` to `/config/savesync/config.ini`; set the hub `host`/`port`/`token` and a `device` name that is
   **unique to this console** (e.g. `switch2-livingroom`). Never reuse a Switch 1 console's device name.
3. Start the hub (`hub/hub.py`) as for Switch 1.
4. Launch hbmenu the kaiHEN way (open a game with **R** held; see kaiHEN's README), then run SaveSync.
   Close the game you are syncing first: a game that is running holds its save open.

The app opens a home menu with **Sync now**, **Settings** and **Quit**; all options (hub address, token, console name,
profiles, games, conflict handling, background timing) are edited in Settings on the Nintendo on-screen keyboard, with
buttons labelled (A) (B) (X) (Y) (L) (R) (+) as described in `../platform_switch1/README.md`. If the keyboard applet isn't
available under kaiHEN, the menu says so and you can edit `/config/savesync/config.ini` on the SD card instead (everything
else in the menus still works; the keyboard is only needed to type text).

## Background sync (plugin + Ultrahand)
`plugin/` is a kaiHEN plugin that does what the Switch 1 sysmodule does: a full pass after boot, a sync after a
game closes, and a periodic check of the hub. It uses the app's config. Conflicts are only logged; resolve them
in the app.

Release zips contain the built plugin and package. To build them yourself:

Needs kaiHEN 1.0.0 or newer on the console, and libkaihen 1.0.0 or newer to build. The `[ounce]` package
repository still had an older libkaihen when this was written, so build it from source once:
```bash
git clone --depth 1 --branch 1.0.0 https://github.com/ouncebrew/kaihen
make -C kaihen/libkaihen && sudo make -C kaihen/libkaihen install
```
Then:
```bash
make -C platform_switch2/plugin stage     # then copy the contents of plugin/dist/ to the SD card root
```
Restart and start kaiHEN. In Ultrahand, open **Packages > SaveSync** for status, on/off, start at boot and
**Sync Now**. The log is `/switch/savesync/sysmodule.log`.

**First run:** back up your saves. The log should have no `Could not open services` line, and should show
`Game <id> running` and `Game closed` around a game. Turning the plugin off while it is syncing can end it after
5 seconds; the sync is redone next time.

**If a game crashes at launch** (error 2011-0102, seen with an earlier build on Switch 2 games), turn the plugin off
and open an issue with the log. An empty file `/config/savesync/diag_idle` loads the plugin without using the
network, accounts or saves, which helps narrow the cause down.
