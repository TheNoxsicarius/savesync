# savesync-steam plugins

A plugin converts a game's save files when Steam and Switch store them differently. The hub and the sync
engine only see the Switch format. Add `plugin = <name>` to the game's section in `steam-games.ini`.

A plugin is any executable (C, Python, a shell script) named `<name>`, using only `a-z 0-9 _ -`.
It is looked for in `~/.config/savesync/plugins/`, then `plugins/` beside `savesync-steam`, then
`../lib/savesync/plugins/` from it. It runs with your permissions, so only install plugins you trust.

## Interface

```
<name> to-switch <file> <in> <out> [<switch-save>...]
<name> to-pc     <file> <in> <out>
```

- `<file>` is the save's relative name, such as `Restore_Points1/x.dat`. Convert `<in>` and write `<out>`.
- Exit with a non-zero status if unsure. Nothing is then synced or changed for that game.
- `<switch-save>` arguments are the Switch's current `user1.dat`, `user2.dat`... from the hub, for games that
  need to match a version. The names follow Silksong's; other games currently get none.
- Give the same output for the same input, and make `to-pc` reversible.

File names must be the same on both sides; plugins convert contents only.

## Included

- `silksong`: Hollow Knight: Silksong. See the [Linux guide](../README.md).
