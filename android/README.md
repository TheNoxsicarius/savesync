# SaveSync for Android (Eden, Peanuts Native)

Untested on a device. Back up your saves first.

Build: run the `android` GitHub workflow (or `gradle -p android :app:assembleDebug`) and install the APK.

1. Start each game once in Eden, then close Eden.
2. Enter the hub details. "Shared name" must match the name your other devices use.
3. **Choose Eden folder**: in the picker's side menu select Eden, then "Use this folder" at the level showing `nand`.
4. **Sync now**.

## Peanuts Native
1. In Peanuts: Settings > Library > Saves folder, pick an empty folder such as `Switch saves`.
2. Start each game once and check that the folder has a `<TITLE ID>` subfolder with its save. Close the game.
3. In SaveSync, choose that same folder, enter the shared name, and sync.

Device saves and other users' saves are not synced.

## Background sync
Turn it on in Settings and allow the battery exemption. A persistent notification shows it is running.
It syncs about 20 seconds after the screen turns off, then about every 15 minutes while it stays off, on unmetered networks only.
Open the app once after force-stopping it.
Conflicts arrive as a notification; nothing is overwritten until you choose.
Fully close games after playing: a suspended game can later save over a downloaded one.

Limits: one profile; default NAND/save location only; the app cannot detect whether Eden is running.
Writes are not atomic. Backups are in `Android/data/dev.savesync.android/files/state/` and are removed on uninstall.
