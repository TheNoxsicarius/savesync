# SaveSync

Keep your Nintendo Switch save files in sync between your own consoles.

Run a small **hub** on a PC, NAS or Docker host. Each console (running homebrew) uploads a game's save when you
finish playing and downloads newer saves that your other consoles uploaded. Nothing is overwritten silently:
downloads are hash-verified, replaced saves are backed up first, and when two consoles changed the same save
you decide which one wins.

> **Early software: read the [status](#status) table.** Part of it has run on real hardware; part of it has only
> been tested on a PC. Always keep your own backups of saves you care about (for example with Checkpoint or JKSV).

```
 Switch (app, or background module) --+
 Switch 2 (app)                      --+-- HTTP -->  Hub  (your PC / NAS / Docker)
 more consoles ...                   --+              saves/<title>_<profile>/   real files you can edit
                                                      .store/                    version history
```

## Features
- **Menus on the console** for everything: hub address, token, this console's name, which profiles and games sync,
  conflict handling, background timing. Uses the Nintendo on-screen keyboard. Buttons are named the Nintendo way
  ((A) confirm, (B) back, (+) save, ...). No config file to hand-edit.
- **Automatic discovery**: finds the saves on the console itself; no list of title IDs to maintain.
- **Background module** (Switch 1, Atmosphere): syncs a game a few seconds after you close it, and checks the hub every
  few minutes for saves uploaded by other consoles.
- **Saves stored as real files on the hub** (`saves/<title id>_<profile>/...`). Edit a file there and your consoles
  pick it up as a new version. Every older version stays recoverable.
- **Safety first**: hash-verified downloads, all-or-nothing writes to the save, local backups before any overwrite,
  conflicts are never auto-resolved in the background, an empty save never overwrites a real one.
- Works across profiles with different names on different consoles (shared names).

## Status

| Part | State |
|---|---|
| Hub (`hub/`) | 34 automated tests, including against the real client. Used with a real console. |
| Sync engine (`core/`) | 140 checks, also under AddressSanitizer/UBSan. A simulated 3-console setup covers conflicts, races, corrupted downloads, crashes mid-write, rollbacks. |
| Switch 1 app (`platform_switch1/`) | An earlier version of the app (config-file only, no menus) **ran on a real Switch 1 and synced 5 games**. The menus and settings screens were added afterwards and are tested on a PC only (against a stand-in for libnx). |
| Switch 1 background module (`platform_switch1/sysmodule/`) | Decision logic is unit-tested (57 checks). **Never run on a console.** The permissions file and several libnx calls are unverified. |
| Switch 2 app (`platform_switch2/`) | Same source as the Switch 1 app, built against libounce. **Built and used for manual sync on a Switch 2**, including a Hades II save shared with a Switch 1. |
| Switch 2 background plugin | **Not written.** It needs kaiHEN's plugin API documentation, which I couldn't read (see [Roadmap](#roadmap)). |
| Eden on Linux (`platform_linux/`) | Automated tests with a real hub and a simulated Eden folder. **Tested by hand with Eden on a Linux PC, syncing with a Switch.** |

If you try it on hardware, please open a *Hardware report* issue, whether it works or not.

## Quick start

**1. Run the hub** on a computer that's on whenever you want to sync (details in [hub/README.md](hub/README.md)):

```bash
cd hub
cp .env.example .env          # set SAVESYNC_TOKEN to a long random string (and UID/GID from `id -u`/`id -g`)
mkdir -p data
docker compose up -d
# no Docker?  SAVESYNC_TOKEN=your-token python3 hub.py --root ./hub-data
```

**2. Put the app on each console.** Build it ([below](#building)) or take it from the Releases page, and copy
`savesync.nro` to `/switch/savesync/savesync.nro` on the SD card.

**3. Open SaveSync on the console** > **Settings**: enter the hub's address, the token, and a name for this console
(unique per console), then **Test connection** and **(+) Save**. Back on the home menu choose **Sync now**.

**4. Repeat on your other consoles** with the same hub and token and a different console name. Close a game before
syncing it: a running game keeps its save locked.

**5. (Optional, Switch 1)** install the [background module](platform_switch1/sysmodule/README.md) to sync automatically.

## Repository layout

| Folder | What it is |
|---|---|
| [`hub/`](hub/README.md) | The server (Python 3, standard library only) + Dockerfile |
| [`core/`](core/README.md) | The sync engine, portable C: manifests, conflict decisions, HTTP client, and the tests |
| [`platform_switch1/`](platform_switch1/README.md) | Switch 1: the interactive app, shared logic, menus (`ui/`), background module (`sysmodule/`) |
| [`platform_switch2/`](platform_switch2/README.md) | Switch 2 / kaiHEN build of the same app |
| [`platform_linux/`](platform_linux/README.md) | Sync client for the Eden emulator on Linux, and for selected Steam games |
| `tools/` | `publish.sh`, `preview_ui.sh` (see every menu screen without a console), Makefile wiring check |

## Building

You need [devkitPro](https://devkitpro.org/) with `switch-dev` (Switch 1), or the Switch 2 devkit
([ounce-devkit](https://github.com/ouncebrew/ounce-devkit)) for Switch 2. Docker works too:

```bash
make -C platform_switch1                       # -> platform_switch1/savesync.nro
make -C platform_switch1/sysmodule stage       # -> platform_switch1/sysmodule/dist/atmosphere/...
# docker run --rm -v "$PWD":/work -w /work devkitpro/devkita64 make -C platform_switch1
```

Everything that doesn't need a console can be tested with `./run_all_tests.sh` (needs `gcc` and `python3`).
`tools/preview_ui.sh` prints every menu screen as it appears on the console.

## Good to know
- **A newer save from another console can't be applied at launch.** A running game holds its save open, so the
  background module checks the hub every few minutes (default 5) while no game is running. Play the same game on two consoles
  back to back before the second has checked and you get a conflict prompt, not a silent overwrite.
- **A console can only receive a save for a game that already has a save slot there.** Start the game once (until it
  creates its save) first.
- **Switch 1 saves on a Switch 2 (and vice versa)** share a hub key only if the title ID is the same; whether the game accepts
  the other generation's save is up to the game. Back up and test one game first.
- **The hub speaks plain HTTP.** Anyone who can reach its port can read the token. Keep it on your home network or a VPN.
- **The text console can't draw button icons** (so you see `(A)`), and non-English characters in game names show as `?`.
  Syncing is unaffected.
- Rolling a save back can upset games with online features. Use the Games screen to leave those out.

## Roadmap
- Switch 2 background plugin (kaiHEN): the decision logic and sync code already exist and are tested; what's missing is the glue to
  kaiHEN's plugin runtime. It needs `libkaihen/PLUGINS.md` and the example plugin from ounce-devkit.
- TLS for the console-to-hub connection (the transport is a four-function interface, so a libcurl/mbedtls version drops in).
- Cache file hashes so large saves aren't re-read on every sync.
- Create a game's save slot on a console that doesn't have one yet.

## Contributing
See [CONTRIBUTING.md](CONTRIBUTING.md). Hardware reports are the most valuable contribution right now.

## License and disclaimer
[MIT](LICENSE). SaveSync is an independent homebrew project. It is not affiliated with or endorsed by Nintendo.
"Nintendo Switch" and button names are used only to describe the hardware. It copies save data between consoles you own;
use it at your own risk and keep backups.
