# SaveSync for Eden (Linux)

Syncs the saves of the [Eden](https://eden-emu.dev) emulator with your hub, alongside your consoles.

**Status:** syncing has been tested by hand with Eden on a Linux PC and a Switch. The automated tests
(`make -C platform_linux test`) use a simulated Eden folder. Still keep your own backups.

```bash
make -C platform_linux install                 # -> ~/.local/bin/savesync-eden
mkdir -p ~/.config/savesync
cp platform_linux/config.example.ini ~/.config/savesync/eden.ini   # set host, token, device
savesync-eden list                             # check profiles and games before syncing
savesync-eden sync                             # one pass; asks about conflicts
savesync-eden watch                            # sync at start, after Eden closes, and on hub changes
```

To run `watch` at login, see `savesync-eden.service`. Stop it before running `sync` by hand.

## Before the first sync
- Back up `~/.local/share/eden/nand/user/save/`.
- Run `list`. A save is matched by title ID **and profile name**. Eden's default profile is called `Eden`,
  so you probably need a line such as `user = Eden|alex`.
- Start each game once in Eden so its save folder exists. If the hub and Eden then both have data,
  you get a conflict prompt the first time.

## Behaviour
- Nothing is read or written while Eden is running.
- A downloaded save replaces the whole folder by rename. Backups are in
  `~/.local/share/savesync/eden/state/<key>/backups/`.
- Both Eden layouts are handled: `user/save/0000000000000000/<profile>/<title>` and, where it exists,
  `user/save/account/<profile>/<title>/0`. Custom NAND and save folders set in Eden are followed.
- `.yuzu_save_size` is Eden's own file: it is never uploaded and is kept in place.
- Only account saves are synced, as on the consoles (not device, cache or system saves).
- The connection is plain HTTP, like the rest of SaveSync.
