# SaveSync overlay for Ultrahand (Switch 1)

Controls the background module: status, **Sync Now**, on/off, start at boot and the last log lines.
Conflicts are still resolved in the SaveSync app.

Used on a real Switch 1. Release zips already contain it; the steps below are for building it yourself.

```bash
sudo dkp-pacman -S switch-curl switch-zlib switch-minizip
git clone --depth 1 --branch v2.7.2 https://github.com/ppkantorski/libultrahand platform_switch1/overlay/lib/libultrahand
make -C platform_switch1/overlay
make -C platform_switch1/sysmodule stage   # the module must be rebuilt too
```

Copy the contents of `overlay/out/` and `sysmodule/dist/` to the SD card root, then reboot.
`sysmodule/dist` includes `boot2.flag`, so the module starts at boot unless you turn that off.
