---
id: BUG-1613
title: Creature Rivals default Middle base distance spawns guests deep inland among high-tier creatures
status: fixed
kind: bug
stage: Creature
reported: 2026-11-28
source: Community Discord report (Хлебушек)
role: guest
versions: 0.8.2.5
fixed_in: 0.8.2.6
branch: main
commits: 04e6e3f7
tests: rivals_creature, make test
signature: Creature Rivals guest spawns far from host starter beach surrounded by high-level creatures
switch: rivals.creature_starter_nest
docs:
related: BUG-1547 BUG-1583
---

## Report
Community player report (Discord, Хлебушек): in Creature Rivals, guests spawn far from the host surrounded by high-level/upgraded wild creatures, making it nearly impossible to progress as a guest compared to the host; guests should spawn in neighboring low-tier nests near the starting zone.

## Root cause
In `mods/coop/creature_rivals_logic.h`, `select_nest_for_guest` did not inspect wild nest HP/tier and for the default `BaseDistance::Middle` picked `pool[n / 2]` across the entire continent. In Spore's Creature stage, wild creature difficulty and HP scale with distance from the starting beach, so the continental median placed Level 1 guests directly into Tier 3-4 inland predator zones.

## Fix
- Added `COOP_FIX("rivals.creature_starter_nest", "BUG-1613", ...)` in `mods/coop/creature_rivals.cpp` and extended `NestCandidate` with `avg_max_hp` (sampled from each wild herd's live members) and `select_nest_for_guest(..., prefer_starter_zone, host_max_hp)` in `mods/coop/creature_rivals_logic.h`.
- Unless players explicitly select `BaseDistance::Far`, `select_nest_for_guest` now filters to neighboring starter-zone nests (`<= 220 m` from host with `avg_max_hp <= host_max_hp * 2 + 15`, with graceful fallbacks), picking adjacent low-tier nests for `Near` and `Middle` while still honoring explicit `Far`.
- Added unit tests in `tests/creature_rivals_tests.cpp`.

## Verification
- PASS run: `out/lab/20261128-125336` (`rivals_creature` PASS, 0 faults; host logs confirmed `pref=Middle, starter=1` assigned `dist=65.0, members=4, avg_hp=6.4`; `pref=Near` assigned `dist=53.8`; `pref=Far` assigned `dist=95.7`).
- Unit tests: `tests/creature_rivals_tests.cpp` (`test_starter_zone_low_tier_nest_selection`) and full `make test` PASS.
- no-fail-run: community Discord report (Хлебушек, 2026-11-28) confirmed against `creature_rivals_logic.h` median inland selection.
