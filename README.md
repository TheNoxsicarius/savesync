# SaveSync

Keep your game saves in sync between your own Nintendo Switch consoles, a Linux PC and Android.

Run a small **hub** on a PC, NAS or Docker host. Each device uploads a game's save when you finish playing and
downloads newer saves that your other devices uploaded. Downloads are hash-verified, replaced saves are backed up
first, and when two devices changed the same save, you decide which one wins.

```
 Switch 1 (app, background module, Ultrahand overlay) --+
 Switch 2 (app, background plugin, Ultrahand package) --+-- HTTP -->  Hub (your PC / NAS / Docker)
 Linux: Eden, selected Steam games --------------------+              saves/<title>_<profile>/   real files
 Android: Eden, Peanuts Native ------------------------+              .store/                    version history
```

## Supported platforms

Each of these has been used on real hardware by the author. That is one person's setup, not broad
compatibility testing, so **keep your own backups**.

| Platform | What you get | Guide |
|---|---|---|
| Hub | Save storage with version history (Python or Docker) | [hub](hub/README.md) |
| Switch 1 (Atmosphère) | App, background module, Ultrahand overlay | [app](platform_switch1/README.md), [module](platform_switch1/sysmodule/README.md), [overlay](platform_switch1/overlay/README.md) |
| Switch 2 (kaiHEN) | App, background plugin, Ultrahand package | [Switch 2](platform_switch2/README.md) |
| Linux | Eden emulator, and Nine Sols and Hades II on Steam | [Linux](platform_linux/README.md) |
| Android | Eden and Peanuts Native | [Android](android/README.md) |

## Quick start

**1. Run the hub** on a computer that is on whenever you want to sync ([details](hub/README.md)):

```bash
cd hub
cp .env.example .env          # set SAVESYNC_TOKEN to a long random string (and UID/GID from `id -u`/`id -g`)
mkdir -p data
docker compose up -d
# no Docker?  SAVESYNC_TOKEN=your-token python3 hub.py --root ./hub-data
```

**2. Install on each device** from the Releases page (or [build it](#building)):

| Download | Install |
|---|---|
| `SaveSync-Switch1-*.zip` | Extract to the SD card root, merging folders, then reboot |
| `SaveSync-Switch2-*.zip` | Extract to the SD card root, then restart and start kaiHEN |
| `SaveSync-Linux-x86_64-*.tar.gz` | Follow the [Linux guide](platform_linux/README.md) |
| `SaveSync-Android-*.apk` | Follow the [Android guide](android/README.md) |

**3. Set up each device** with the same hub address and token, and a **different device name**. On a console, open
SaveSync, go to **Settings**, choose **Test connection**, then **(+) Save**.

**4. Sync once by hand** (**Sync now**) and resolve any first-time conflicts before relying on background sync.

## How syncing behaves
- A save is matched by **title ID and profile name**. Use the same shared name everywhere.
- Conflicts are never resolved in the background. Open the app (or run `sync` on Linux) to choose.
- A device normally needs a save slot before it can receive one: start each game there once.
- Close games fully before syncing. The background parts wait while a game is running.
- Switch 1 and Switch 2 share a save only when the title ID matches, and whether a game accepts the other
  version's save depends on the game. Test one game at a time.

## Known limits
- **The hub speaks plain HTTP.** Keep it on your home network or a VPN; do not expose it to the internet.
- Launching a game in the middle of a background pass is the riskiest moment. On Switch 2 an earlier build
  crashed Switch 2 games at launch (error 2011-0102, out of session memory). Current builds hold far fewer sessions;
  if you see it again, turn the plugin off and report it.
- Large saves are re-read and re-hashed on every sync.
- Steam support depends on the game using the same save format on PC and Switch. Converting formats is not supported.

## Building

```bash
make -C platform_switch1                     # Switch 1 app       (devkitPro switch-dev)
make -C platform_switch1/sysmodule stage     # Switch 1 module
make -C platform_switch1/overlay             # Switch 1 overlay   (see its README first)
make -C platform_switch2                     # Switch 2 app       (ounce-devkit)
make -C platform_switch2/plugin stage        # Switch 2 plugin    (see the Switch 2 guide)
make -C platform_linux                       # Linux clients      (gcc)
gradle -p android :app:assembleDebug         # Android            (JDK 17, Android SDK/NDK)
```

Everything that doesn't need a console is tested by `./run_all_tests.sh` (needs `gcc` and `python3`).

## Repository layout

| Folder | What it is |
|---|---|
| `hub/` | The server (Python 3, standard library only) and Dockerfile |
| `core/` | The sync engine in portable C ([details](core/README.md)) |
| `platform_switch1/` | Console app and menus, shared logic, module, overlay |
| `platform_switch2/` | Switch 2 build and plugin |
| `platform_linux/` | Eden and Steam clients |
| `android/` | Android app |

## Contributing
See [CONTRIBUTING.md](CONTRIBUTING.md); releases are described in [RELEASING.md](RELEASING.md).

## Licence and disclaimer
SaveSync's source is [MIT](LICENSE). Release binaries include third-party libraries, and the Switch 1 overlay is
distributed under the GPL: see [THIRD_PARTY.md](THIRD_PARTY.md). SaveSync is an independent homebrew project, not
affiliated with or endorsed by Nintendo. Use it at your own risk and keep backups.

## Windows hub manager

An optional PySide6 desktop manager for the Python hub is available in
[`windows_app/`](windows_app/README.md). It starts/stops the existing hub,
shows its logs, checks the titles endpoint, and lists synchronized titles.
It is additive; the existing command-line and Docker workflows are unchanged.
