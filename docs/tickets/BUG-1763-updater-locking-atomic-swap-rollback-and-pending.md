---
id: BUG-1763
title: "Updater Atomicity & Locking: Move apply_pack Under Lock, Unique .sporecoop-old Backups, Fix try_update_lock TOCTOU, Check steam_api_orig Loader, and Harden Rollback & pending.h"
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
related: BUG-0114, BUG-0150, BUG-0243, BUG-0851, BUG-1019, BUG-1425
---

## Report
Source verification of `updater/winupdate.cpp`, `updater/pending.h`, and `installer/install.cpp` confirmed 6 cross-process locking, swap atomicity, and rollback bugs:
1. **[HIGH - `UPD-02`] `apply_pack()` performs `steam_api_orig.dll` backup, existence checks, and `.new` staging outside the update lock, and silently runs unlocked on lock timeout or access denied (`updater/winupdate.cpp:29-49, 445-515`):**
   - `apply_pack()` checks `!exists(orig)` (`446`), backs up `steam_api_orig.dll` (`451`), records `s.had` (`471`), enforces `kOnlyIfMissing` (`472`), and writes all `<target>.new` files (`478`) BEFORE calling `take_update_lock(root, 10000)` at line `488`.
   - If `do_uninstall()` restores `steam_api_orig.dll` -> `steam_api.dll` while holding the lock during Phase 1, `apply_pack()` then overwrites the restored original `steam_api.dll` without backing it up, destroying `steam_api_orig.dll`.
   - On `WAIT_TIMEOUT` or `ERROR_ACCESS_DENIED`, `take_update_lock()` returns `nullptr` and `apply_pack()` silently proceeds unlocked.
2. **[HIGH - `UPD-03`] Single fixed `.sporecoop-old` backup filename causes `ERROR_ACCESS_DENIED` on any second update or uninstall while Spore is still open (`updater/winupdate.cpp:495-505`; `installer/install.cpp:410-418`):**
   - After Update 1 renames mapped DLLs to `<name>.sporecoop-old` (`SEC_IMAGE` in `SporeApp.exe`), a second update or `do_uninstall()` calls `DeleteFileW(s.old)` and `MoveFileExW(s.target, s.old, MOVEFILE_REPLACE_EXISTING)`. Windows fails with `ERROR_ACCESS_DENIED` (5), not `ERROR_SHARING_VIOLATION` (32), so line `498` fails to defer and rolls back with `"access denied: run as administrator?"`.
3. **[MEDIUM - `UPD-11`] TOCTOU race in `try_update_lock()` lets `do_uninstall()` proceed completely unlocked (`updater/winupdate.cpp:701-720`):**
   - If `take_update_lock(root, 0)` (`706`) fails while Process A holds the mutex and Process A then releases/closes the last handle before `OpenMutexW` (`715`), `OpenMutexW` returns `ERROR_FILE_NOT_FOUND` and line `717` returns `true` with `*held == nullptr`, letting `do_uninstall()` run completely unlocked.
4. **[MEDIUM - `UPD-13`] `apply_pack()` does not check whether an existing `steam_api_orig.dll` is itself SporeCoop's loader (missing `BUG-1425` guard) (`updater/winupdate.cpp:445-455`):**
   - `apply_pack()` checks only `if (!exists(orig))` (`446`). If `steam_api_orig.dll` is a copy of SporeCoop's loader (guarded in `install.bat:31` and `install.cpp:403`), `apply_pack()` installs the loader into `steam_api.dll`, causing infinite recursive DLL loading on launch.
5. **[MEDIUM - `UPD-14`] `apply_pack()` rollback and write paths clobber prior pending `.new` files, truncate `sporecoop.pending` on write failure, leave partial `.new` files, and delete `s.target` before restoring `s.old` (`updater/winupdate.cpp:411-421, 478-483, 564-567, 576-586`):**
   - Staging directly to `s.target + L".new"` (`474`) and deleting `s.fresh` in `rollback:` (`582`) overwrites/deletes a deferred `.new` from an earlier update.
   - `write_all(list, old)` (`564`) opens `sporecoop.pending` with `CREATE_ALWAYS` (`413`), truncating existing entries if `WriteFile` fails.
   - A failed `write_all(s.fresh, ...)` (`478`) leaves the truncated `s.fresh` on disk because `s` was not yet pushed to `steps`.
   - `rollback:` (`578-581`) calls `DeleteFileW(s.target)` before `MoveFileExW(s.old, s.target, ...)`, leaving `s.target` missing if restore fails.
6. **[MEDIUM - `UPD-15`] `sc_apply_pending_unlocked()` deletes `sporecoop.pending` on `ReadFile` failure and rewrites it non-atomically with `CREATE_ALWAYS` (`updater/pending.h:60-65, 112-120`):**
   - If `ReadFile()` (`60-61`) fails or reads short, `got = 0`, `left = 0`, and line `119` deletes `sporecoop.pending`, permanently stranding all `.new` files.
   - When `left > 0`, line `113` rewrites `sporecoop.pending` with `CREATE_ALWAYS` without checking `WriteFile` or using temp+rename.

## Root cause
File-staging and lock acquisition were ordered backwards, backup filenames collided on consecutive swaps, and pending-list/rollback writes lacked atomic temp-file replacement.

## Fix
1. Acquire the update lock at the start of `apply_pack()` with a tri-state lock result (abort on timeout or `ERROR_ACCESS_DENIED`), re-check existence under the lock, omit `MOVEFILE_REPLACE_EXISTING` for `kOnlyIfMissing`, and retry `take_update_lock(root, 0)` in `try_update_lock()` when `OpenMutexW` returns `ERROR_FILE_NOT_FOUND`.
2. When `exists(orig)`, verify `inspect_loader(orig, orig_loader) && !orig_loader`, re-backing up from `steam_api.dll` if valid or failing cleanly.
3. Generate unique backup names still ending in `SC_OLD_SUFFIX` (`<target>.<pid>-<counter>.sporecoop-old`) in both `apply_pack()` and `do_uninstall()`, which `cleanup_old_unlocked()` (`649`) already removes automatically.
4. Stage new files to `<target>.sporecoop-tmp` and rename to `.new` only when deferring; write `sporecoop.pending` atomically via temp+`MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)`; delete partial `p` inside `write_all()` on failure; in `rollback:`, only `DeleteFileW(s.target)` when `!s.moved_old`.
5. In `sc_apply_pending_unlocked()`, return `-1` without deleting `sporecoop.pending` if `!ReadFile(...) || got != size`, and rewrite `kept` atomically via temp+rename.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Extend `tests/updater_tests.cpp` / Wine updater tests to simulate consecutive swaps while a `.sporecoop-old` DLL is mapped, `steam_api_orig.dll` containing the loader tag, rollback with existing deferred `.new`, lock contention/timeout, and `pending.h` short read.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
