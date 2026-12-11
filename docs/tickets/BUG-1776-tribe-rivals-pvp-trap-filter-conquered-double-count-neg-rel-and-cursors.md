---
id: BUG-1776
title: "Tribe Rivals Combat & Diplomacy: filter_citizen_damage omits pol for traps/bombs/pets (TRIBE-03), mark_conquered double-counts dead NPCs (TRIBE-04), negative rel drops unsynced (TRIBE-06), hover cursor leaks (TRIBE-17)"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (TRIBE-03, TRIBE-04, TRIBE-06, TRIBE-17)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, tribe_coop, rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe
switch:
signature:
docs:
related:
---

## Report
1. TRIBE-03 (`tribe_rivals.cpp:1343`, `tribe.cpp:4804`): `filter_citizen_damage` lacks `pol`, letting Traps/Fire Bombs/Beastmaster bypass Neutral/Ally/PvP shield.
2. TRIBE-04 (`tribe_rivals_logic.h:328,356`): `mark_conquered` leaves rivals' `Allied` status intact, double-counting dead villages toward win threshold and F9 Influence.
3. TRIBE-06 (`tribe_rivals.cpp:1312,3218`): negative NPC relation drops never sync, disabling `Smooth Over` and reverting Guest icons every 1.5s.
4. TRIBE-17 (`tribe_rivals.cpp:1394,1445`): War hover shows Attack/Raid with 0 selected units; Social hover shows Tame on Epics.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Pass `pol` into `filter_citizen_damage` using `attacker_owner_of`; clear non-conqueror NPC relations on `mark_conquered` and exclude conquered NPCs from Influence UI; sync negative relation transitions in `h_ApplyRel`/`host_eval_tick`; gate hover cursors on local selection and `!is_epic_animal`.

## Verification
- no-fail-run: code/unit-verified Tribe Rivals PvP/NPC/cursor audit fixes (`TRIBE-03,04,06,17`) covered in `tests/tribe_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `tribe_coop` (`20261211-013529`), `rivals_tribe`, `rivals_tribe_abilities_pets`, `rivals_tribe_wipe` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
