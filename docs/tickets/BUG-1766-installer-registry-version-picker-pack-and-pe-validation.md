---
id: BUG-1766
title: "Installer Detection & Selection: Fix RegGetValueW WOW64 Flags/Buffer Overflow, GUI Version Auto-Select, /pack: Override, /S GOG 2016 Block, and code_sha Integer Overflow"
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
related: BUG-0391, BUG-1125, BUG-1545
---

## Report
Source verification of `installer/setup.cpp` and `installer/install.cpp` confirmed 5 installer detection, version-selection, and validation bugs:
1. **[HIGH - `UPD-01`] `reg_str()` passes `KEY_WOW64_*` access flags as `RegGetValueW` `dwFlags` and never resets `sz` between loop iterations (`installer/setup.cpp:64-72`):**
   - Line 68-69 passes `RRF_RT_REG_SZ | KEY_WOW64_32KEY` (`0x0202`) / `KEY_WOW64_64KEY` (`0x0102`) into `RegGetValueW`'s `dwFlags`. Those are `RegOpenKeyExW` access masks, NOT `RRF_SUBKEY_WOW6432KEY` (`0x20000`) / `RRF_SUBKEY_WOW6464KEY` (`0x10000`), failing to switch WOW64 registry views and returning `ERROR_INVALID_PARAMETER` (87) on strict Windows builds, breaking GOG, EA, and Steam auto-detection.
   - `DWORD sz = sizeof b;` (`67`) is declared outside the loop. If iteration 1 returns `ERROR_MORE_DATA` and writes a required byte size > `sizeof b` into `sz`, iteration 2 passes that inflated `sz` with stack buffer `b`, creating a stack buffer overflow.
2. **[HIGH - `UPD-04`] `rebuild_versions()` locks `g_selected_ver` to an outdated local `.pack` during `WM_CREATE`, preventing GUI from auto-selecting a newer GitHub release on `WM_INFO` (`installer/setup.cpp:254-320, 511, 566`):**
   - During `WM_CREATE` (`511`), `ri.ok == false`, so `rebuild_versions()` selects an older local `SporeCoop-0.8.5.pack` and writes `g_selected_ver = "0.8.5"` (`319`).
   - When `check_thread` finishes with newer `ri.rel.version == "0.8.7"` and posts `WM_INFO` (`566`), line `311` finds `"0.8.5"` (`sel >= 0`), bypassing lines `312-315` and leaving the stale version selected.
3. **[HIGH - `UPD-08`] Explicit `/pack:<file>` argument is silently ignored and replaced by a GitHub download on read failure, newer remote release, or non-standard filename (`installer/install.cpp:210-226, 238-296`; `installer/setup.cpp:266, 451-452`):**
   - If `/pack:` points to a missing or corrupt file, `read_pack_file()` (`install.cpp:239`) fails, `err` is discarded, and lines `282-295` silently download from GitHub.
   - If `/pack:` is an older local version while GitHub has a newer release, line `282` overrides `/pack:` with GitHub.
   - If `/pack:`'s filename does not match `SporeCoop-<ver>.pack`, `pack_version_of()` (`setup.cpp:266`) returns `""`, `rebuild_versions()` selects GitHub's latest version, and `setup.cpp:452` overrides `/pack:`.
4. **[MEDIUM - `UPD-19`] Silent mode (`/S`) bypasses the GOG 2016 unsupported-build block (`kGog2016Sha`, `BUG-1125`) (`installer/setup.cpp:679-691`; `installer/install.cpp:228-315`):**
   - GUI mode (`setup.cpp:330-335, 375`) and `install.bat` (`15-20`) block GOG 2016 `SporeApp.exe`, but `SporeCoopSetup.exe /S` calls `inst::do_install()` directly with no `kGog2016Sha` check.
5. **[LOW - `UPD-20`] 32-bit `size_t` integer overflow in `code_sha()` PE section bounds checks (`installer/setup.cpp:172-208`):**
   - Unchecked 32-bit unsigned additions `o + 40` (`192`) and `(size_t)raw + n` (`200`) wrap around on malformed PE headers (e.g., `raw = 0xFFFFFFF0`, `n = 0x20`), reading out of bounds at `d.begin() + raw` (`205`).

## Root cause
Registry API flag misuse, missing explicit-user-selection tracking, implicit `/pack:` fallback to GitHub, GUI-only build validation, and unchecked 32-bit PE offset arithmetic.

## Fix
1. In `reg_str()`, open the subkey with `RegOpenKeyExW(root, key, 0, KEY_READ | view, &h)`, reset `DWORD sz = sizeof b;` inside the loop, call `RegGetValueW(h, nullptr, value, RRF_RT_REG_SZ, nullptr, b, &sz)`, and close `h`.
2. Track `bool g_user_selected_ver` (set only on `/version:` CLI arg or `CBN_SELCHANGE`); preserve `g_selected_ver` at line `311` only when `g_user_selected_ver` is `true`.
3. When `!opt.pack.empty()`, require `read_pack_file(opt.pack, ...)` to succeed (return `Result::Failed` with `err` on failure), never fall back to or override with GitHub, and read the pack's header version in `setup.cpp` when `pack_version_of()` is empty.
4. Move the `kGog2016Sha` unsupported-build check into `inst::do_install()` (so both GUI and `/S` enforce it).
5. Use subtraction bounds checks (`raw > d.size() || n > d.size() - raw`, `o > d.size() || 40 > d.size() - o`) in `code_sha()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit/Wine installer tests covering `reg_str` 32/64-bit views and `ERROR_MORE_DATA`, GUI `WM_CREATE` -> `WM_INFO` newer release selection, `/pack:` failure/older/custom-name behavior, `/S` rejection on GOG 2016 SHA, and malformed PE `code_sha()` overflow inputs.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
