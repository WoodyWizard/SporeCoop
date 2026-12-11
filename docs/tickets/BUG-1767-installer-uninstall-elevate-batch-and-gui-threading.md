---
id: BUG-1767
title: "Installer Reliability: Preserve sporecoop.version on Partial Uninstall, Fix Drive-Root /dir: Escaping & Dropped CLI Flags, Clean Pending Files in Batch Scripts, and Fix GUI Threading"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0139, BUG-0851, BUG-0853, BUG-1425
---

## Report
Source verification of `installer/{install.cpp,setup.cpp,install.bat,uninstall.bat}` confirmed 5 uninstall, CLI elevation, batch script, and GUI threading bugs:
1. **[MEDIUM - `UPD-10`] `do_uninstall()` deletes `sporecoop.version` even when earlier file deletions fail, disabling GUI Uninstall while `Data\SporeCoop.package` remains (`installer/install.cpp:317-325, 430-446`):**
   - If `Data\SporeCoop.package` is locked while DLLs delete, the loop (`435-440`) still deletes `mods\sporecoop.version`. `has_sporecoop()` (`317-325`) does not check `Data\SporeCoop.package` or symbol files, disabling the GUI Uninstall button while files remain.
2. **[MEDIUM - `UPD-16`] Trailing-backslash quote escaping breaks `/dir:` in `elevate()` and `uninstall.bat` on drive-root installs, and `elevate()` drops CLI flags (`installer/setup.cpp:458-467`; `installer/uninstall.bat:9, 13`):**
   - On a drive-root install (`D:\SporebinEP1`), `chosen_root()` returns `D:\` (`trim_slash` preserves `size() <= 3`) and `SCROOT` is `D:\`, producing `"/dir:D:\"` which escapes the closing `"` under `CommandLineToArgvW` and corrupts `g_opt.dir`.
   - `elevate()` forwards only `/dir:` and `/version:`, dropping `/pack:`, `/api:`, `/downgrade`, and `/log:`.
3. **[MEDIUM - `UPD-17`] `install.bat` and `uninstall.bat` (`:nosetup`) ignore `mods\sporecoop.pending` and `.new`/`.sporecoop-old` files (`installer/install.bat:38-50`; `installer/uninstall.bat:24-66`):**
   - If a prior in-game update left `Data\SporeCoop.package.new` + `mods\sporecoop.pending`, installing a newer version via `install.bat` leaves `sporecoop.pending` and `*.new` behind, so `loader.c` overwrites the fresh install with the older `.new` on next launch.
   - `uninstall.bat :nosetup` likewise leaves `sporecoop.pending`, `*.new`, and `*.sporecoop-old` files behind.
4. **[MEDIUM - `UPD-18`] Detached `check_thread` races with CRT global destructors on early exit, and `job_thread` performs synchronous cross-thread `SetWindowTextW` (`installer/setup.cpp:381-401, 421-427, 513, 717-719`):**
   - `WM_CREATE` (`513`) detaches `check_thread` (`CloseHandle`), and `wWinMain` (`717-718`) waits only for `g_job`. Closing setup while `list_releases()` is in flight runs CRT destructors for `g_rel` (destroying its mutex) and `g_opt` while `check_thread` still accesses them.
   - `job_thread` (`425`) calls synchronous cross-thread `SetWindowTextW(g_status, b)`, sending `WM_SETTEXT` across threads (deadlock/race hazard during modal boxes or `elevate()`'s `PostQuitMessage`).
5. **[LOW - `UPD-21`] `CreateThread` failure in `start_job()` permanently freezes the setup window and leaks `Job*` (`installer/setup.cpp:446-456`):**
   - `start_job()` sets `g_busy = true`, allocates `new Job{...}`, and calls `CreateThread` (`455`) without checking `g_job == nullptr`. On failure, `g_busy` stays `true` forever, blocking `WM_CLOSE` (`603`) and leaking `j`.

## Root cause
Uninstall status checks omitted package files, Win32 command-line quoting did not account for drive-root trailing backslashes, fallback batch scripts were not updated alongside `pending.h`, and GUI background threads lacked ownership/message-posting discipline.

## Fix
1. In `do_uninstall()`, delete `mods\sporecoop.version` only when `failed.empty()`, and check `Data\SporeCoop.package` (and SporeCoop symbol files) in `has_sporecoop()`.
2. Add a Win32 argument-quoting helper in `elevate()` (doubling trailing backslashes before `"`), forward `/pack:`, `/api:`, `/downgrade`, and `/log:`, and pass `"/dir:%SCROOT%\."` in `uninstall.bat:13`.
3. Remove `mods\sporecoop.pending` and SporeCoop `*.new` files in `install.bat`, and clean up `mods\sporecoop.pending`, `*.new`, and `*.sporecoop-old` in `uninstall.bat :nosetup`.
4. Hold `check_thread`'s shared state (`ReleaseBox`, options, `HWND`) in a `std::shared_ptr` (or track/join/cancel cleanly before process exit), and post download progress from `job_thread` via `PostMessageW` (e.g. `WM_PROGRESS`) instead of cross-thread `SetWindowTextW`.
5. In `start_job()`, if `!g_job`, `delete j; g_busy = false;`, display an error in `g_status`, and call `refresh()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Wine installer tests covering partial uninstall (locked `SporeCoop.package`), drive-root `elevate()` argument quoting + flag forwarding, `install.bat`/`uninstall.bat` cleanup of `sporecoop.pending`/`*.new`, early GUI close while `check_thread` is slow, and `CreateThread` failure recovery.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
