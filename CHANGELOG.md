# Changelog

## Unreleased
- Switch: large downloads are committed in parts, fixing "file I/O error" on saves such as Silksong's.
- Linux: `savesync-steam` plugins for games whose Steam and Switch save formats differ.
- Linux: Hollow Knight: Silksong (native and Proton), through the `silksong` plugin.

## 0.2.0
**Switch 1**
- Background module, with fixes for hub lookups and stopping a pass when a game launches.
- New Ultrahand overlay: status, Sync Now, on/off, start at boot, recent log.

**Switch 2**
- New kaiHEN background plugin with an Ultrahand package.
- The plugin holds few service sessions, addressing error 2011-0102 when launching Switch 2 games.

**Linux**
- New `savesync-eden` for the Eden emulator.
- New `savesync-steam` for Nine Sols and Hades II (Proton), with games definable in `steam-games.ini`.

**Android**
- New app for Eden and Peanuts Native, with background sync.

**Project**
- Release packages for every platform; third-party licence notices.

## 0.1.0 (first public version)
- Hub with real, editable save files, version history, hand-edit detection, Docker support.
- Sync engine with conflict detection, hash-verified downloads, backups, crash-safe writes.
- Switch 1 interactive app with home / settings / games / profiles menus and the Nintendo on-screen keyboard.
- Switch 1 background module (Atmosphere sysmodule): syncs after a game closes and checks the hub periodically.
- Switch 2 / kaiHEN build of the interactive app.
- **Verified on hardware:** an earlier, menu-less version of the Switch 1 app synced real saves. Everything else is PC-tested only.
