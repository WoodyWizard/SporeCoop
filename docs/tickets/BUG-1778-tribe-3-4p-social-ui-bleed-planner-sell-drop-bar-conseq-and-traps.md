---
id: BUG-1778
title: "Tribe Polish & 3-4p: Together concurrent social lockout (TRIBE-09), Rivals social UI bleed (TRIBE-12), away sell dupe (TRIBE-13), final Drop throttled (TRIBE-14), bar slot scan (TRIBE-15), consequence cards/KO (TRIBE-16), trap proxy save leak (TRIBE-18)"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (TRIBE-09, TRIBE-12, TRIBE-13, TRIBE-14, TRIBE-15, TRIBE-16, TRIBE-18)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, tribe_coop, tribe_play, chaos_tribe, rivals_tribe, rivals_tribe_abilities_pets
switch:
signature:
docs:
related:
---

## Report
1. TRIBE-09 (`tribe.cpp:5624`): Together social sync broadcasts only the first `SocialSession*`, locking out 2nd concurrent performing Guest.
2. TRIBE-12 (`tribe.cpp:1176,1295`): `ScopedSocialUi` misses visibility/widget state, letting Guest performances open/close Host's social bar.
3. TRIBE-13 (`tribe_rivals.cpp:1163`): `h_CommunityEditorSell` skips relay during `local_play()` (food dupe on Host editor return).
4. TRIBE-14 (`tribe.cpp:7092,7167`): 50ms throttle drops reliable final `Drop` after `Rotate`.
5. TRIBE-15 (`tribe.cpp:5778,2406`): misaligned 6-slot ability bar scan churns rebuilds and misses `remove_tool`.
6. TRIBE-16 (`tribe.cpp:5212,5249,6008`): partial history fallback, KO chieftain casting, and Together Guest bar checking Host's leader.
7. TRIBE-18 (`tribe.cpp:796,3829`): Guest trap proxies (`0x061494BE`) not destroyed on reset or stripped on save.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Route per-Guest `SocialSession*`; guard social UI visibility during Guest BT ticks; relay sells during `local_play()`; add `is_final` flag to `kCmdMoveTool`; rebuild Guest bar on owned bitmask change + `remove_tool`; fix card fallback, KO check, and Guest co-chieftain bar check; destroy/strip trap proxies.

## Verification
- no-fail-run: code/unit-verified Tribe social, planner, drop throttle, bar, consequence, and trap proxy fixes (`TRIBE-09,12..16,18`) covered in `tests/tribe_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `tribe_coop`, `tribe_play`, `chaos_tribe` (`20261211-013529`), `rivals_tribe`, `rivals_tribe_abilities_pets` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
