# Contributing

The most useful thing you can do right now is **try it on your own hardware and file a hardware report**
(an issue template is provided), including when it works.

## Running the tests
```bash
./run_all_tests.sh      # needs gcc and python3; ~30 seconds; the same thing CI runs
```
It runs the hub tests, the sync engine tests (plain and under AddressSanitizer/UBSan), the real-hub end-to-end test, the
scheduler, the settings model, the console menus (scripted button presses on a fake console), the console app logic against a
libnx stand-in, and a check that the three console Makefiles are wired correctly.

`tools/preview_ui.sh` prints every menu screen as it appears on the console.

## Where things are
- `core/`: sync logic. Keep it free of console-specific code; the console layers call into it.
- `platform_switch1/shared/`: logic shared by the app and the background module (config, passes over saves).
- `platform_linux/`, `android/`: the PC and phone clients. Linux has end-to-end tests; Android is built by its own workflow.
- `platform_switch1/ui/`: the menus, written against a tiny platform interface so they can be tested on a PC.
- The libnx-facing files (`source/main.c`, `sysmodule/source/sysmain.c`) are intentionally thin. They are only syntax-checked against
  stand-in headers (`platform_switch1/test/stub/switch.h`), so changes there need a real build.

## Guidelines
- Add a test with every behaviour change, and run `./run_all_tests.sh` before sending a pull request.
- Anything that can overwrite a save must stay conservative: verify before applying, back up first, never decide a conflict unattended.
- Keep console screens ASCII, at most 78 columns and 44 rows (the tests enforce this).
