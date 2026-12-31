# SaveSync for Switch 2 (kaiHEN)

The interactive SaveSync app for a Switch 2 running kaiHEN. It is the **same source** as the Switch 1 app
(`../platform_switch1/source/main.c` + `../platform_switch1/shared/app.c` + `../core`), built against
libounce (libnx for Switch 2) instead of libnx. It talks to the **same hub** and uses the **same config format**.

**Status:** built and used for manual sync on a Switch 2. A Hades II save moved successfully between it,
a Switch 1 and Steam. Other games are untested.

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

## Earlier first-run notes
*The app has since been built and run (see Status above). These notes predate that; items not exercised by
manual sync may still be unverified.*

Written from kaiHEN's and libounce's public documentation, without a Switch 2 or the Switch 2 devkit. The Makefile wiring
is checked (`tools/check_makefiles.sh`) and the app logic is tested on a PC, but nothing has touched the real libounce.
Things to watch when you first try it, roughly most to least likely:
1. **Build:** `switch2_rules` / `switch2_cpu.mk` variable names. The Makefile assumes libounce sets `LIBNX` and
   (optionally) `ARCH` like libnx's template does. If the compiler or linker can't find headers or `-lnx`, send me the output.
2. **Save scan:** `fsOpenSaveDataInfoReader` may behave differently on Switch 2. If it fails the app now prints
   `Could not scan the console's saves (0x...)`; add `title =` lines to the config to sync specific games instead.
3. **Keyboard:** the software keyboard (a system applet) may not launch under kaiHEN. If it doesn't, the Settings screen
   says "The on-screen keyboard isn't available" the moment you press (A) on a text field.
4. **Profiles/names/network:** startup prints a `Warning:`/`Note:` line with the raw result code for any service that
   fails to initialise (network, profiles, game names). Report those codes.
5. **The launching game:** the game you used to start hbmenu may be reported as "cannot open save"; try launching
   hbmenu via a game you don't sync.
6. **Save access itself:** that Switch 2 save archives open and write through the same calls. Checkpoint's Switch 2
   fork backs saves up, which suggests reading works; writing back (restoring) is the part its README lists as untested.

## Background sync (plugin + Ultrahand)
`plugin/` is a kaiHEN plugin that does what the Switch 1 sysmodule does: a full pass after boot, a sync after a
game closes, and a periodic check of the hub. It uses the app's config. Conflicts are only logged; resolve them
in the app.

**Status: not yet run on a console.** The sync logic is the tested Switch 1 code; the plugin itself has only been
type-checked against libounce's and kaiHEN's headers.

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

**Known problem:** with the plugin on, Switch 2 games (including Hades II Switch 2 Edition) have crashed at
launch with error 2011-0102 (out of server session memory), while a Switch 1 game started normally. The plugin
now holds fewer service sessions, which has not been confirmed to fix it. Keep the plugin off unless you are
diagnosing it. An empty file `/config/savesync/diag_idle` makes the plugin load without using the network,
accounts or saves.

**First run:** back up your saves. Check the log has no `Could not open services` line, then open a game: the log must
show `Game <id> running`, and `Game closed` after you close it. If it doesn't, turn the plugin off. Turning it off
while it is syncing can end it after 5 seconds; the sync is redone next time.
