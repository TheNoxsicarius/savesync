# SaveSync core

The sync engine: portable C99, no console-specific calls (files via stdio/dirent/stat, network via BSD sockets).
Console programs mirror a save into a plain folder, call `ss_sync_title()`, and copy the result back.

```c
ss_http_cfg hc = {"192.168.1.10", "8484", "your-token"};
ss_transport t = ss_http_transport(&hc);
ss_config cfg = {0};                       /* always zero-initialise: new optional fields are appended over time */
cfg.device = "switch1-bedroom"; cfg.keep_backups = 3;
ss_result r;
int rc = ss_sync_title(&t, &cfg, "0100ABCD01234000_alex", work_dir, state_dir, &r);
```

## How a sync decides
The device remembers the hub version it last synced and that save's manifest.

| this device changed | hub changed | action |
|---|---|---|
| no | no | nothing |
| yes | no | push |
| no | yes | pull |
| yes | yes, identical | adopt the hub version |
| yes | yes, different | **conflict**: your policy or `on_conflict` callback decides; the loser is kept |

Commits carry the base version; the hub rejects stale bases (409) so two consoles can't overwrite each other.
If the hub moved mid-sync, the engine rescans and decides again.

## Safety rules
- Downloads are hash-verified in a temp folder **before** the live save is touched.
- Every pull first backs up the local save (`keep_backups`, default 3).
- A pull is guarded by a marker, so a crash mid-apply resumes the pull instead of looking like a local edit.
- An empty local save is never pushed (`SS_ERR_EMPTY`) unless `allow_empty_push` is set.
- A hub older than the device's last sync is refused (`SS_ERR_ROLLBACK`).
- A wrong token is reported as such (`SS_ERR_AUTH`), not as a network failure.
- Paths are validated on both sides (no `..`, absolute paths, backslashes or control characters).

## Optional hooks in `ss_config`
- `on_conflict(user, key, local, hub)`: replaces `policy` on a real conflict; return `SS_PUSH` or `SS_PULL`, or anything else to skip.
- `after_pull(user, work_dir)`: runs after a pull is applied to `work_dir` and before state is recorded. Write the folder back to the real
  save and commit there; if it fails the pull stays pending and is redone next run.

## Tests
`make test` (optimized build) and `make asan` (AddressSanitizer + UBSan) from this folder; `tests/e2e.sh` runs the real hub against the real
client. Always run both builds: the sanitizer build once hid an uninitialised-field bug that the plain build crashed on.

## Known limits
Files are re-hashed on every sync (no cache). Not thread-safe (static I/O buffers, sized for low-stack background modules).
Empty directories aren't synced. One hub, one shared token, no TLS in the bundled client.
