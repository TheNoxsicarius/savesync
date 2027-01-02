# Third-party code in SaveSync's binaries

SaveSync's own source is MIT licensed (see `LICENSE`). The release builds also contain these libraries:

| Binary | Library | Licence |
|---|---|---|
| Switch 1 app and background module | [libnx](https://github.com/switchbrew/libnx) | ISC |
| Switch 2 app and plugin | [libounce](https://github.com/ouncebrew/libounce) 20261127 | ISC |
| Switch 2 plugin | [libkaihen](https://github.com/ouncebrew/kaihen) 1.0.0 | ISC |
| Switch 1 overlay (`savesync.ovl`) | [libultrahand](https://github.com/ppkantorski/libultrahand) v2.7.2 | GPL-2.0 (libtesla) and CC-BY-4.0 (libultra) |

Because it includes GPL code, **`savesync.ovl` is distributed under the GPL, version 2**. Its complete source is this
repository at the release's tag (`platform_switch1/overlay/`) together with libultrahand at the tag above.
libultrahand is by ppkantorski and contributors.
