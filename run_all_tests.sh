#!/usr/bin/env bash
# Runs every test suite on a PC (needs gcc, python3). Exit status 0 = all green.
cd "$(dirname "$0")"
fails=0
run() { # name command...
  local name=$1; shift
  printf '%-44s' "$name"
  if out=$("$@" 2>&1); then echo "ok   $(echo "$out" | grep -E "checks|Ran [0-9]+ tests|all passed" | tail -1)"
  else echo "FAIL"; echo "$out" | tail -15 | sed 's/^/    /'; fails=$((fails+1)); fi
}
run "hub (python unittest)"            bash -c 'cd hub && python3 -m unittest test_hub'
run "core, optimized build"            make -C core test
run "core, ASan + UBSan"               make -C core asan
run "end to end (real hub + C client)" bash -c 'make -C core >/dev/null && bash core/tests/e2e.sh'
run "scheduler"                        bash -c 'gcc -std=c99 -Wall -Wextra -Wpedantic -O2 platform_switch1/sysmodule/source/sched.c platform_switch1/sysmodule/test/test_sched.c -o /tmp/ss_sched_test && /tmp/ss_sched_test'
run "settings model (config parse/write)" bash -c 'gcc -std=gnu99 -Wall -Wextra -Wpedantic -O2 -Iplatform_switch1/shared -Icore/include platform_switch1/shared/prefs.c platform_switch1/test/test_prefs.c -o /tmp/ss_prefs_test && /tmp/ss_prefs_test'
run "settings menus (scripted buttons)" bash -c 'gcc -std=gnu99 -Wall -Wextra -Wformat-truncation=2 -O2 -Iplatform_switch1/ui -Iplatform_switch1/shared -Icore/include platform_switch1/shared/prefs.c platform_switch1/ui/settings_ui.c platform_switch1/test/test_settings_ui.c core/src/*.c -o /tmp/ss_sui_test && /tmp/ss_sui_test'
run "settings menus under ASan + UBSan" bash -c 'gcc -std=gnu99 -g -O1 -fsanitize=address,undefined -Iplatform_switch1/ui -Iplatform_switch1/shared -Icore/include platform_switch1/shared/prefs.c platform_switch1/ui/settings_ui.c platform_switch1/test/test_settings_ui.c core/src/*.c -o /tmp/ss_sui_asan && /tmp/ss_sui_asan'
run "switch app logic (libnx stub)"   bash platform_switch1/test/host_test.sh
run "switch app logic, sysmodule build" env HOST_DEFS=-DSS_NO_NS bash platform_switch1/test/host_test.sh
run "linux (Eden) end to end"          make -C platform_linux test
run "docs: relative links resolve" python3 tools/check_links.py
run "makefile wiring (3 console builds)" bash tools/check_makefiles.sh
run "libnx-facing syntax: app + sysmodule" bash -c '
  S=platform_switch1
  gcc -std=gnu99 -Wall -Wextra -DSTUB_UI -fsyntax-only -I$S/test/stub -I$S/shared -I$S/ui -I$S/source -Icore/include $S/source/main.c &&
  gcc -std=gnu99 -Wall -Wextra -DSTUB_UI -DSTUB_SYS -fsyntax-only -I$S/test/stub -I$S/shared -I$S/sysmodule/source -Icore/include $S/sysmodule/source/sysmain.c $S/sysmodule/source/log.c &&
  echo "all passed"'
make -C core clean >/dev/null 2>&1; rm -rf platform_linux/build platform_switch1/build hub-data; find . -name __pycache__ -prune -exec rm -rf {} \; 2>/dev/null
echo; [ $fails -eq 0 ] && echo "ALL SUITES PASSED" || echo "$fails SUITE(S) FAILED"
exit $fails
