---
id: BUG-1765
title: "In-Game Autoupdate: Fix g_url Data Race/UAF, Abort apply_pack After Unload/Shutdown, and Normalize Drive-Root Paths"
status: fixed
kind: crash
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
related: BUG-0060, BUG-0241, BUG-0243, BUG-1015
---

## Report
Source verification of `mods/coop/autoupdate.cpp` and `updater/pending.h` confirmed 3 threading/UAF and drive-root path bugs:
1. **[HIGH - `UPD-06`] Data race and Use-After-Free on `g_url` between `check_thread` and `autoupdate::command("url", val)` (`mods/coop/autoupdate.cpp:120, 282-286, 296`):**
   - `check_work()` (`120`) passes a direct reference to global `g_url` into `upd::latest_release(g_url, r, err)` without locking `g_mu` or making a local copy.
   - Calling `coop.update url <new>` (`283-284`) mutates `g_url` under `g_mu`, reallocating/freeing its buffer while `check_thread` holds a dangling `const std::string&` across WinHTTP retries (30+ s). Line `296` also reads `g_url` unlocked.
2. **[HIGH - `UPD-07`] `apply_work()` does not check `g_unloaded` before calling `upd::apply_pack()`, swapping game files mid-shutdown or hot-reload (`mods/coop/autoupdate.cpp:158-171`):**
   - While `apply_thread` is downloading (`158`), `mod.reload coop` or game exit sets `g_unloaded = true` (`205-210`) without waiting. When `download_pack()` completes, `apply_work()` never checks `g_unloaded` before calling `upd::apply_pack()` (`168`), swapping `steam_api.dll`, `sporekit.dll`, and `coop.dll` on disk mid-reload or while `ExitProcess` is terminating threads.
3. **[LOW - `UPD-22`] `autoupdate::game_root()` drops the trailing backslash on drive-root installs (`D:`) and does not guard against an empty root (`mods/coop/autoupdate.cpp:31-41, 168, 197`; `updater/pending.h:135`):**
   - On `D:\SporebinEP1\mods`, stripping two path components leaves `L"D:"`. `sc_lock_name()` (`pending.h:135`) passes `L"D:"` to `GetFullPathNameW`, resolving to the current working directory on `D:` instead of `D:\` and producing a different mutex name than `SporeCoopSetup.exe` (`L"D:\\"`).
   - If fewer than two path separators exist, `game_root()` returns `L""`, which `init()` (`197`) and `apply_work()` (`168`) pass directly into `cleanup_old()` / `apply_pack()`.

## Root cause
Background autoupdate threads shared `g_url` unsafely, lacked a pre-apply cancellation check, and assumed `game_root()` always had at least one directory component below the drive root.

## Fix
1. Copy `g_url` to a local `std::string url` under `g_mu` at the top of `check_work()`, and lock `g_mu` when reading `g_url` at line `296`.
2. Check `if (g_unloaded.load()) return;` immediately before calling `upd::apply_pack(...)` (and propagate a cancel flag into `download_pack()` so downloads abort promptly on `shutdown()`).
3. In `game_root()`, append `L'\\'` whenever `m.size() == 2 && m[1] == L':'`, and abort `cleanup_old()` / `apply_pack()` if `game_root()` is empty.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit/TSan tests for concurrent `coop.update url` + `check_work()`, `g_unloaded` abort before `apply_pack`, and `game_root()` drive-root (`D:\SporebinEP1\mods` -> `D:\`) + malformed path handling.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
