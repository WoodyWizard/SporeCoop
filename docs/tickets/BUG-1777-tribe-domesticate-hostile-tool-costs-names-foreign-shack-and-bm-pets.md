---
id: BUG-1777
title: "Tribe Interactions: Domesticate allows Hostile animals (TRIBE-07), wrong tool buy/refund costs & swapped names (TRIBE-08), FindExisting teleports foreign shacks (TRIBE-10), Beastmaster wipes Guest pet pol (TRIBE-11)"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (TRIBE-07, TRIBE-08, TRIBE-10, TRIBE-11)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, tribe_coop, tribe_play, rivals_tribe, rivals_tribe_abilities_pets
switch:
signature:
docs:
related:
---

## Report
1. TRIBE-07 (`tribe_logic.h:989`): `species_rel < 4` allows `5` (Hostile) domestication and >80m distance check drops Guest walk-to-tame orders.
2. TRIBE-08 (`tribe_rivals_logic.h:662,901,1016`): `tool_buy_cost` undercharges Guests and `tribe_tool_name` swaps Stone Axe/Torch/Spear and Gathering/Fishing hut names.
3. TRIBE-10 (`worldobj.cpp:804-830`): `FindExisting` omits owning-tribe check, teleporting neighbor NPC/rival shacks within 80m for 0 food.
4. TRIBE-11 (`tribe.cpp:7290,947`): `flush_bm_unenchant_task` passes `nullptr` tribe to `unenchant_beastmaster_animal`, wiping domesticated pet political IDs to `0xFFFFFFFF`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Require `species_rel == 4 || species_rel == 6` and allow `DoAction(25)` walk at >80m; fix `tool_buy_cost` (25 for 1..6, 20 for 7..9), `tool_sell_refund`, and `tribe_tool_name`; check `F<void*>(t, 0x1F8) == f->want_tribe` in `worldobj.cpp`; pass owning tribe `LiveRef` and preserve `pet+0xB65 != 0` political ID on Beastmaster expiry.

## Verification
- no-fail-run: code/unit-verified Tribe domesticate, tool cost/name, `FindExisting`, `bundle_mgr`, and Beastmaster fixes (`TRIBE-07,08,10,11`, `CORE-11`) covered in `tests/tribe_tests.cpp` & `tests/tribe_rivals_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `tribe_coop`, `tribe_play` (`20261211-013529`), `rivals_tribe`, `rivals_tribe_abilities_pets` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
