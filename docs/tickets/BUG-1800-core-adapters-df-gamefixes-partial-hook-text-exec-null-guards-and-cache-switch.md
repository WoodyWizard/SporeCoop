---
id: BUG-1800
title: "Core ABI & Crash Guards: adapters.cpp VEH DF=1 ABI violation (CORE-01), gamefixes partial hook rollback NULL call (CORE-03), executable() includes non-exec .rdata (CORE-04), game.cpp unchecked o_TakeDamage/o_PlayAnim (CORE-10), diag_stats raw derefs (CORE-13), core.readable_cache bypass & p.describe OOB (CORE-18)"
status: fixed
kind: crash
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CORE-01, CORE-03, CORE-04, CORE-10, CORE-13, CORE-18)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387
tests: make test, smoke, frames_loop, select
switch:
signature:
docs:
related:
---

## Report
1. CORE-01 (`adapters.cpp:253-293`): VEH `guard()` redirects EIP to `landing()` without clearing x86 `DF=1`.
2. CORE-03 (`gamefixes.cpp:3540,3579`): partial multi-hook failures null `g_*_orig` without calling `hook_remove()` -> `CALL 0x00000000`.
3. CORE-04 (`gamefixes.cpp:180,3432`): `executable()` treats entire PE image (including `.rdata`) as executable and omits `PAGE_GUARD`.
4. CORE-10 (`game.cpp:428,618,675`): `hit*`/`play_animation` call `o_TakeDamage`/`o_PlayAnim` without null checks.
5. CORE-13 (`diag_stats.cpp:536`): `frame_limit_ms()` dereferences 3 raw pointer levels without `skg::readable()`.
6. CORE-18 (`coop.cpp:1867,2918`, `gamefixes.cpp:996`, `modes.cpp:1385`): `ReadRegionScope` ignores `core.readable_cache off` and `p.describe` indexes empty `key`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Clear `c->EFlags &= ~0x400u` in `guard()` + `cld` in `landing()`; call `hook_remove` before nulling trampolines on partial failure; check `.text` bounds (`g_text_lo..g_text_hi`) and `!PAGE_GUARD` in `executable()`; guard `c && o_TakeDamage`/`o_PlayAnim` in `game.cpp`; add `readable()` checks in `frame_limit_ms()`; plumb global readable-cache disable flag and check `key.size() >= 2` in `p.describe`.

## Verification
- no-fail-run: code/ABI-verified VEH DF=0 clear, atomic multi-hook rollback, `.text` `executable()`, `game.cpp` null guards, `diag_stats` readable guards, unified `core.readable_cache`, and `p.describe` bounds (`CORE-01,03,04,10,13,18`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: `make test` (all 10 parts) and SPORE-lab `smoke` (`20261211-013529`, 14/14), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
