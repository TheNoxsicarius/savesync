# Third-party code in SaveSync's binaries

SaveSync's own source is MIT licensed (see `LICENSE`). The release builds also contain these libraries:

| Binary | Library | Licence |
|---|---|---|
| Switch 1 app and background module | [libnx](https://github.com/switchbrew/libnx) | ISC |
| Switch 2 app and plugin | [libounce](https://github.com/ouncebrew/libounce) 20261127 | ISC |
| Switch 2 plugin | [libkaihen](https://github.com/ouncebrew/kaihen) 1.0.0 | ISC |
| Switch 1 overlay (`savesync.ovl`) | [libultrahand](https://github.com/ppkantorski/libultrahand) v2.7.2 | GPL-2.0 (libtesla) and CC-BY-4.0 (libultra) |

The `silksong` plugin ports the save format and version handling from
[SilkSync](https://github.com/notrealryan/SilkSync), used under the MIT licence:

> Copyright (c) 2026 notrealryan
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
> documentation files (the "Software"), to deal in the Software without restriction, including without limitation
> the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
> to permit persons to whom the Software is furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of
> the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
> THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
> CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
> IN THE SOFTWARE.

Because it includes GPL code, **`savesync.ovl` is distributed under the GPL, version 2**. Its complete source is this
repository at the release's tag (`platform_switch1/overlay/`) together with libultrahand at the tag above.
libultrahand is by ppkantorski and contributors.
