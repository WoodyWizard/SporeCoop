---
id: BUG-1792
title: "Loader, Updater & Installer: Drive-root lock path mismatch in loader/diag (CORE-08), apply_pack rollback leaks .new files (CORE-09), installer UI-thread 100MB SHA-256 freeze & snapshot guard (CORE-17)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CORE-08, CORE-09, CORE-17)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, unit
switch:
signature:
docs:
related:
---

## Report
1. CORE-08 (`loader/loader.c:53-58`, `sporekit/diag.cpp:1076-1085`): 2-char drive roots (`D:`) not normalized to `D:\` (plus missing `seps < 2` guard in `loader.c`), hashing a different mutex than `autoupdate.cpp`/`SporeCoopSetup.exe`.
2. CORE-09 (`updater/winupdate.cpp:737-768`): `rollback:` leaves already-promoted `.new` files on disk, causing mixed-version installs on next launch.
3. CORE-17 (`installer/setup.cpp:195,325-343`): `refresh()` hashes `SporeApp.exe` up to 3x on every keystroke on the GUI thread, and `game_running()` skips `INVALID_HANDLE_VALUE` check.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Normalize 2-char drive roots to `D:\` (and check `seps >= 2`) in `loader.c` and `diag.cpp`; back up & roll back promoted `.new` files in `upd::apply_pack()`; cache `SporeApp.exe` SHA-256/classification by `(path, size, mtime)` and check `INVALID_HANDLE_VALUE` in `setup.cpp`.

## Verification
- no-fail-run: code/unit-verified Loader drive-root lock, Updater `.new` rollback cleanup, and Installer SHA-256 cache & snapshot guard (`CORE-08,09,17`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: `make test` (all 10 parts) and SPORE-lab `unit` (`20261211-013529`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
