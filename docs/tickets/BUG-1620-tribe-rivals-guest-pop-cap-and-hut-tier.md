---
id: BUG-1620
title: Tribe Rivals guest population cap stuck at NPC archetype limit (4) and missing hut tier progression
status: fixed
kind: bug
stage: Tribe
reported: 2026-11-28
source: Discord #bug-reports (madar4404, SporeCoop-report-20261128-174132.zip)
role: guest
versions: 0.8.2.4, 0.8.2.5
fixed_in: 0.8.2.9
branch: main
commits: f8a8f1a4
tests: rivals_tribe_pop_cap, rivals_tribe_polish, make test
signature: cTribe::MaxPopulation (0x00C8EC70) returns NPC table cap (4) for taken-over guest tribe + post-deduction guest BabyBorn food double-check
switch: rivals.tribe_guest_pop_cap
docs: docs/re/tribe.md
related: BUG-0645 BUG-1548 BUG-1571 BUG-1580 BUG-1587
---

## Report
Discord `#bug-reports` thread `"There are very few members in my tribe, and 4 creatures aren't enough. 7 would be better."` (`madar4404`, `SporeCoop-report-20261128-174132.zip`, Steam `3010a413`, guest on `v0.8.2.4`, host on `v0.8.2.5`, Tribe Rivals): even with a full 5/5 green Tribe progress bar and 66 food, the guest (`Sámli`) stayed stuck at 4 tribe members with a Tier-0 hut and logged `tribe: guest skipped CMD_BABY at pop cap or insufficient food (BUG-1580)` 6 times.

## Root cause
Disassembly of `SporeCoop::cTribe_MaxPopulation` (`0x00C8EC70`), `CanAddBaby` (`0x00CD58D0`), and the Add Baby click handler (`0x00CDC7C5`) revealed three compounding causes:
1. `cTribe_MaxPopulation` (`0x00C8EC70`) checks `cTribe +0x550` (`mTribeArchetype`, values `1..31`) BEFORE checking `IsPlayerOwned`. Because guest tribes in Tribe Rivals are taken-over NPC tribes with non-zero `+0x550`, `cTribe_MaxPopulation` bypassed the player tribe `6/9/12` table (`0x168D228`) and returned the NPC archetype cap from `0x1695460` (typically `4`), blocking both `CanAddBaby` and Add Baby clicks past 4 members.
2. Spore's Add Baby click handler (`0x00CDC871`) deducts 10 food immediately, while `TribeStage_BabyBorn` (`0x00CD74A0`) fires 5-8 seconds later. `tribe_rivals::can_local_buy_baby()` re-checked `tribe_food(mt) >= 10` on the guest's already-deducted food balance, silently dropping `CMD_BABY` whenever the guest clicked Add Baby with 10-19 food.
3. Because `wsync.tribe_level` skips copying the host's hut level in Tribe Rivals (`BUG-1554`), guest tribes never upgraded `cTribe +0x38` (hut tier) or updated the Tribe HUD cap (`[TribeHud_ptr] +0x10`) as the guest allied or conquered NPC tribes, and dead non-chieftain corpses in `tribe::members()` could inflate pop cap checks.

## Fix
- Added `COOP_FIX("rivals.tribe_guest_pop_cap", "BUG-1620", ...)` in `mods/coop/tribe_rivals.cpp` and pure helpers in `mods/coop/tribe_rivals_logic.h`:
  - Hooked `SporeCoop::cTribe_MaxPopulation` (`0x00C8EC70`) to return `tribe_pop_cap(tribe_hut_tier(t))` (`6 / 9 / 12`) for every player-owned tribe while Tribe Rivals is active.
  - Added monotonic hut tier (`cTribe +0x38`) and Tribe HUD cap (`[TribeHud_ptr] +0x10`) upgrades (`0 -> 6`, `1 -> 9`, `2+ -> 12` subjugated NPC tribes) on both Host (inside `host_sync_npc_rels_to_guests()` before sending `SK_NPC_RELS`, and in `host_eval_tick()`) and Guest (on perspective swap, `SK_NPC_RELS`, and periodic tick).
  - Updated `can_local_buy_baby()` on guests to gate only on pop cap (`can_guest_forward_baby()`), leaving authoritative food verification and deduction to the host's `handle_guest_baby()`.
  - Updated member cap counting (`counted_tribe_members()`) to count live citizens plus a knocked-out chieftain while excluding dead non-chieftain corpses.

## Verification
- Wine lab ON/OFF twin (`out/lab/20261129-232100`):
  - `rivals_tribe_pop_cap` (ON): **PASS** (33 s, 0 faults; verified `tier=0 max=6 hud=6`, growth to 6 with 7th baby refused, 1st NPC ally -> `tier=1 max=9 hud=9` and growth to 9, 2nd NPC ally -> `tier=2 max=12 hud=12` and growth to 10).
  - `rivals_tribe_pop_cap_off` (`SPORE_FIX_OFF=rivals.tribe_guest_pop_cap`): **FAIL** (45 s; reproduced `tier=0 max=4 hud=6` and stuck `my_tier=0 my_max_pop=4` after 1st and 2nd NPC alliances).
- Regression run: `SPORE_LANE=5 python3 tools/tests/coop_rivals_tribe_polish.py` -> `RESULT: OK` (0 faults).
- Unit tests and static lint: `make test` (`tribe_rivals_tests` ASan+UBSan, `unit-tools`, `unit-lint`, `tools/static_guard_lint.py`) PASS.
