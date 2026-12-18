# SaveSync background module (Switch 1, Atmosphère)

Runs from boot with no screen. It keeps this console's saves in sync with your hub:

- **A game closes** -> a few seconds later that title's save is uploaded (or a newer hub save is applied).
- **Every few minutes** (default 5) -> one cheap request asks the hub "did any other console upload something?"
  and pulls only what changed.
- **After boot** (default 60 s) -> one full pass over every save, as the interactive app does.

It shares its sync code with the interactive app (`../shared/app.c`) and reads the **same**
`/config/savesync/config.ini` (re-read before every pass, so edits apply without a reboot).

## What it will not do
- **Resolve conflicts.** If this console and the hub both changed a save, it logs `CONFLICT: ...` and
  leaves both untouched. Open the SaveSync app to choose (A = hub's, Y = keep this console's). It asks once
  per hub version, so the log isn't spammed.
- **Touch a save while a game is running.** A running game holds its save open. This is also why a newer
  hub save can't be applied *at launch*: it is applied the next time the module checks (within `interval`
  minutes) while no game is running. If you play on console A, then immediately start the same game on
  console B before B has checked, you will get a conflict instead of a silent overwrite.
- **Run while the interactive app is open** (the app holds `/switch/savesync/app.lock`; a lock older than
  15 minutes is treated as a crashed app's leftover).
- **Run offline.** Work waits and retries with a growing delay.

## Build and install
```
cd platform_switch1/sysmodule
make stage          # needs devkitPro (switch-dev), or the Docker line at the top of the Makefile
```
Copy the `dist/atmosphere` folder onto the SD card root (merging with the existing `atmosphere` folder).
You get:
```
/atmosphere/contents/4200000000005353/exefs.nsp
/atmosphere/contents/4200000000005353/toolbox.json      (lets sysmodule managers list/start it)
/atmosphere/contents/4200000000005353/flags/boot2.flag  (start at boot; delete this to stop auto-start)
```
Reboot (or start it from a sysmodule manager). Keep `savesync.nro` too: it resolves conflicts.

You can change these in the interactive app: **Settings > Background module** (no hand-editing needed).
They are stored as these optional config lines (all have defaults):
```
interval   = 5     # minutes between hub checks; 0 = never (only after games close + at boot)
boot_delay = 60    # seconds after boot before the first full pass
exit_delay = 5     # seconds after a game closes before its sync
```

## Is it working? Read the log
`/switch/savesync/sysmodule.log` (rotates at ~200 KB, one `.old` kept). Times are seconds since the module started.
```
[     1s] SaveSync background module 0.1.0 started (pm=1 nifm=1 account=1 socket=1)
[     1s] first full pass in 60s; hub check every 300s
[    61s] Full pass... / Found 12 save(s) ... / Full pass: 0 synced, 12 unchanged ...
[  900s] Game 0100ABCD01234000 closed - syncing its save
[  905s]   uploaded -> v4 (1 file(s))
```
- **No log file at all** -> the module never started (see Troubleshooting).
- `pm=0` -> it can't see which game is running, so no sync after a game closes; only the boot pass and hub checks work.
- `nifm=0` / `socket=0` -> it believes it is offline and will never sync.

## Safety
- It uses the same engine as the app: downloads are hash-verified before the live save is touched, writes
  to the save are all-or-nothing, an empty save never overwrites the hub, and every overwritten save is
  backed up under `/switch/savesync/state/<key>/backups/`.
- **To stop it:** delete `/atmosphere/contents/4200000000005353/flags/boot2.flag` (or the whole
  `4200000000005353` folder) from the SD card on a PC, and reboot.
- A buggy sysmodule can show an Atmosphère error screen at boot. If that happens, remove the folder above
  on a PC; nothing else on the console is modified by installing it.

## Not tested on hardware: what to suspect first
This was written without access to a console or the real libnx/devkitPro toolchain. Everything that does
not depend on the console passes its tests (scheduler: 57 checks; sync logic: against the real hub). These
parts have **only** been syntax-checked against my own stand-in headers:
1. **`main.json` (permissions).** The syscall and service lists are from memory. A missing entry means the
   kernel kills the process the first time it uses it: you would see *no log file* or a log that stops early.
   Compare against a known-working sysmodule's JSON (e.g. sys-ftpd-light, sys-clk) if so.
2. **libnx names** in `sysmain.c`: `socketGetDefaultInitConfig` / `SocketInitConfig` fields,
   `pmdmntGetApplicationProcessId`, `pminfoGetProgramId`, `fake_heap_start/end`. Compile errors will point at them.
3. **Build tools:** `elf2nso`, `npdmtool`, `build_pfs0` invocations in the Makefile.
4. **Behavior:** that a game's program id equals the title id used for its save; that its save can be opened
   ~5 s after the process ends; that the account and filesystem services accept a sysmodule's requests.
5. **Memory:** a 2 MB heap, 128 KB main-thread stack. Huge saves (thousands of files) are untested.

If something fails, send me the log and the exact error and I'll fix it.

## Troubleshooting
| Symptom | Likely cause |
|---|---|
| No `sysmodule.log` after boot | Not started: check the three files exist at the paths above, `boot2.flag` present, Atmosphère version, or `main.json` permissions |
| Log stops right after "started" | A missing syscall/service permission, or heap/stack too small |
| `pm=0` | `pm:dmnt` / `pm:info` not granted or libnx name mismatch |
| "Hub unreachable" | Hub not running, wrong `host`/`port`, firewall, or Wi-Fi not up yet (it retries) |
| "cannot open save ... still running" repeatedly | The game really is still running, or something else holds the save |
| `CONFLICT:` lines | Both sides changed: open the SaveSync app |
