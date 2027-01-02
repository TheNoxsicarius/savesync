# SaveSync for Linux: Eden and Steam

Release tarballs contain ready-built `x86_64` programs: copy them to `~/.local/bin/` instead of running
`make ... install`, and use the example `.ini` and `.service` files from the same folder.

## Eden

Syncs the saves of the [Eden](https://eden-emu.dev) emulator with your hub, alongside your consoles.

Used with Eden on a Linux PC, syncing with a Switch. The automated tests (`make -C platform_linux test`) use a
simulated Eden folder. Still keep your own backups.

```bash
make -C platform_linux install                 # -> ~/.local/bin/savesync-eden
mkdir -p ~/.config/savesync
cp platform_linux/config.example.ini ~/.config/savesync/eden.ini   # set host, token, device
savesync-eden list                             # check profiles and games before syncing
savesync-eden sync                             # one pass; asks about conflicts
savesync-eden watch                            # sync at start, after Eden closes, and on hub changes
```

To run `watch` at login, see `savesync-eden.service`. Stop it before running `sync` by hand.

### Before the first sync
- Back up `~/.local/share/eden/nand/user/save/`.
- Run `list`. A save is matched by title ID **and profile name**. Eden's default profile is called `Eden`,
  so you probably need a line such as `user = Eden|alex`.
- Start each game once in Eden so its save folder exists. If the hub and Eden then both have data,
  you get a conflict prompt the first time.

### Behaviour
- Nothing is read or written while Eden is running.
- A downloaded save replaces the whole folder by rename. Backups are in
  `~/.local/share/savesync/eden/state/<key>/backups/`.
- Both Eden layouts are handled: `user/save/0000000000000000/<profile>/<title>` and, where it exists,
  `user/save/account/<profile>/<title>/0`. Custom NAND and save folders set in Eden are followed.
- `.yuzu_save_size` is Eden's own file: it is never uploaded and is kept in place.
- Only account saves are synced, as on the consoles (not device, cache or system saves).
- The connection is plain HTTP, like the rest of SaveSync.

## Steam games (`savesync-steam`)

Syncs selected Proton games with their Switch version's save. Built in:

| Game | Synced files | Tested by hand |
|---|---|---|
| Nine Sols | `saveslotN/flags.sav` | Switch to Steam |
| Hades II | `ProfileN.sav`, `ProfileN.v.sav`, `ProfileN_Temp.sav` | Both directions between Steam and Switch 1 and Switch 2 (both Switch editions) |

```bash
make -C platform_linux install
cp platform_linux/steam.example.ini ~/.config/savesync/steam.ini   # set host, token, profile
savesync-steam list    # check the key and the save folder
savesync-steam sync    # or: watch (see savesync-steam.service)
```

- Sync the game from the Switch first; the PC never creates the hub entry.
- Only the listed files are touched. Other files in the Switch save (such as `PlayerPrefs`) are preserved on the hub.
- Back up the game's save folder before the first sync. If Steam Cloud reports a conflict at the next
  launch, choose the local files.

### Adding games
Copy `platform_linux/steam-games.ini` to `~/.config/savesync/` and add a section. The file replaces
the built-in list, so keep the sections you want.

1. Fill in `appid`, `switch` (title ID), `path`, `file` and `process`.
2. Sync the game from the Switch, then run `savesync-steam list`. It shows which files on each side
   sync, and which Switch files are only kept on the hub.
3. Check that the save files have the same names and format on both sides. Matching names alone don't
   prove that the format is the same.
4. Back up both saves, then `savesync-steam sync`. Restart `watch` after editing the file.

Not supported: names that differ between Steam and Switch, format conversion, native Linux versions,
and saves kept outside the Proton user folder (for example Steam `userdata`).

