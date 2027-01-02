# Making a release

1. Set the version in `platform_switch1/Makefile`, `platform_switch2/Makefile`, `platform_switch1/overlay/Makefile`,
   `platform_switch1/sysmodule/source/sysmain.c` and `android/app/build.gradle` (raise `versionCode` too).
2. Move the CHANGELOG's *Unreleased* entries under the new version.
3. Merge to `main` and check that the `tests`, `build` and `android` workflows pass.
4. Dry run: Actions > **release** > *Run workflow* on `main`. Download `release-packages`, install from it on
   each device and check that sync works.
5. Tag and push:
   ```bash
   git switch main && git pull
   git tag -a v0.2.0 -m "SaveSync 0.2.0"
   git push origin v0.2.0
   ```

The Android APK is a debug build signed with a temporary key, so each release has a different signature:
users must uninstall the old app first, which removes its settings and local backups.
