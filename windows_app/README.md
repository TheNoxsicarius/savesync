# SaveSync Hub Manager for Windows

This optional PySide6 desktop application starts and stops the existing `hub/hub.py`
server, displays its output, checks the authenticated `/v1/titles` endpoint, and
shows title keys with their current versions. It does not replace or modify the
hub protocol and does not alter Linux or Docker operation.

## Run from source

Install Python 3.10+ and dependencies:

```powershell
py -m pip install -r windows_app/requirements.txt
py windows_app/app.py
```

The default hub script path points to this repository's `hub/hub.py`. Choose a
different script if you keep the hub elsewhere. Set a token before starting unless
you deliberately enable no-auth for testing on a trusted network.

The manager launches the hub as a child process. Closing the manager asks whether
to stop that process. The title list refreshes every five seconds while the hub
process is running.

## Build a standalone executable

```powershell
py -m pip install PyInstaller
py -m PyInstaller --noconfirm --windowed --name SaveSyncHubManager windows_app/app.py
```

The executable is created under `dist/`. The hub's `hub.py` must remain available
as a separate file (or be distributed alongside the application); the manager
does not bundle or rewrite the server.
