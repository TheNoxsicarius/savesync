# Changelog

## Unreleased
- Switch 1: Ultrahand overlay for the background module (status, Sync now, on/off, start at boot, recent log). Not yet run on a console.
- Switch 1 background module: keep the service manager open so hub lookups can work; use one network session. Not yet run on a console.
- Switch 2 plugin: holds fewer service sessions (aimed at error 2011-0102 when launching Switch 2 games).
- Background sync (Switch 1 and 2) stops between saves when a game is launched.
- Switch 2: background sync plugin for kaiHEN with an Ultrahand package (not yet run on a console).
- `savesync-steam`: games are now defined in `steam-games.ini`, with file patterns.
- New: `savesync-steam`, syncing Nine Sols and Hades II (Steam, Proton) with their Switch saves. Hades II tested both ways with Switch 1 and Switch 2; Nine Sols from Switch to Steam.
- Switch 2 app: built and used for manual sync on real hardware.
- New: `platform_linux/`, syncing the Eden emulator's saves on Linux (`savesync-eden`). Tested by hand with Eden, syncing with a Switch.

## 0.1.0 (first public version)
- Hub with real, editable save files, version history, hand-edit detection, Docker support.
- Sync engine with conflict detection, hash-verified downloads, backups, crash-safe writes.
- Switch 1 interactive app with home / settings / games / profiles menus and the Nintendo on-screen keyboard.
- Switch 1 background module (Atmosphere sysmodule): syncs after a game closes and checks the hub periodically.
- Switch 2 / kaiHEN build of the interactive app.
- **Verified on hardware:** an earlier, menu-less version of the Switch 1 app synced real saves. Everything else is PC-tested only.
