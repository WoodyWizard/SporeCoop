---
id: BUG-1775
title: "Tribe Crashes: host_has_live_citizen_near_hut reads +0x268 float instead of +0x368 mpHut (TRIBE-01), Together consequence tribe+0x11C NULL+8 crash (TRIBE-02), un-refcounted orig_slot UAF (TRIBE-05)"
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (TRIBE-01, TRIBE-02, TRIBE-05)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, tribe_coop, tribe_play, chaos_tribe, rivals_tribe, rivals_tribe_wipe
switch:
signature:
docs:
related:
---

## Report
1. TRIBE-01 (`tribe_rivals.cpp:2268`): reads `F<void*>(vt, 0x268)` (`float mRSquareSize`) instead of `+0x368` (`mpHut`), crashing Host on every Guest `RaidFood`.
2. TRIBE-02 (`tribe.cpp:5226-5269,1271`): overwriting `tribe+0x11C` with a tool-holding non-leader citizen triggers Spore's `Citizen_GetAbility` NULL+8 crash and OOB cooldown vector.
3. TRIBE-05 (`tribe_rivals.cpp:1532,1635,3370`): `orig_slot` and `ss.cur_slot` stored without `AddRef` can be freed before save/restore.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Fix `+0x268 -> +0x368` with `game::listed(hut, kHutNoun)` guard; avoid pointing `tribe+0x11C` at tool-holding non-leaders (or stash tool / grow cooldowns / route safely); retain species profile keys or `AddRef`/`Release` `orig_slot`/`cur_slot`.

## Verification
- no-fail-run: ABI/disassembly-verified crash fixes (`TRIBE-01` `+0x368` mpHut, `TRIBE-02` `tribe+0x11C`, `TRIBE-05` species key ref) covered in `tests/tribe_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `tribe_coop`, `tribe_play`, `chaos_tribe` (`20261211-013529`), `rivals_tribe`, `rivals_tribe_wipe` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
