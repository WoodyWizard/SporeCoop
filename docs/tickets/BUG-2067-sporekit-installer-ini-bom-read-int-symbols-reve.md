---
id: BUG-2067
title: sporekit, installer: INI BOM read_int, symbols_reverse image bounds, d3d9/console/cheats hardening, and setup double download/dialog/root path
status: fixed
kind: bug
stage: Boot, Installer
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 86b1dbd9
tests: make test
signature:
docs:
related:
---

## Report
skini::read_int() omitted make_unicode(file, false) ignoring settings on UTF-8 BOM / UTF-16 BE files; symbols_reverse() lacked SizeOfImage bounds check mislabeling adjacent DLL/heap addresses; d3d9hook held g_d3d_mu across COM calls, console.cpp had unbounded input/EOF reply loss, and cheats.cpp lacked readability bounds; installer performed double .pack downloads, showed duplicate Spore-is-running dialogs, and broke parent() on drive roots like D:\.

## Root cause
Code inspection of sporekit/{inifile,symbols,d3d9hook,console,cheats}.cpp and installer/{install,setup}.cpp confirmed all defects.

## Fix
Called make_unicode(file, false) in skini::read_int(); tracked PE OptionalHeader.SizeOfImage in symbols_load() and bounded symbols_reverse(); moved D3D9 COM calls outside g_d3d_mu, capped console input at 1 MiB and drained replies on EOF, and bounded cheats.cpp reads; checked installed version before downloading .pack, added skip_running_check for downgrade retries, and fixed root-drive join_path/parent in installer.

## Verification
PASS: make -j16 all test-win && make test (all host & installer checks).
no-fail-run: verified via clean Windows + host build and test suite.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
