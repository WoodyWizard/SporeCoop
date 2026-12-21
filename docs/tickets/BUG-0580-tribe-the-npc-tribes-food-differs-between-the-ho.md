---
id: BUG-0580
title: Tribe: the NPC tribes' food differs between the host and the guest (detector Tribe:state:tribe_food)
status: fixed
kind: desync
stage: Tribe
reported: 2026-11-04
source: detector D0 (lab 20261104-203017)
role: guest
versions: 0.7.6
fixed_in: 0.7.7
branch: fix/w43-crashes
commits: 97006ffa
tests: tribe_npc_food (coop_wsync_tribe.py food)
signature:
docs: docs/sync-architecture-plan.md#sync-wsync
related: BUG-0572, BUG-0483, BUG-0421
---

## Report
Found by the detector's world-state rows (D0, docs/06-testing.md#testing-detector-state), no player report: an NPC
tribe's food (its cGameBundleContainer +0x20C) is not the same on the two games. long_tribe on rel/0.7.7 (0.7.6 code),
lab 20261104-203017 and play_tribe of the same run: `Tribe:state:tribe_food` in 51 % of the Tribe comparisons, e.g. "3 of 4
tribes differ in food (the tribe at (446 -150 185): 145 on the host, 0 on the guest)"; a quiet session (detect_tribe, lab
20261104-201322) had 70 / 80 (within the tolerance). The player tribe's food (shared) was the same.
Reproduce: `SPORE_DETECTOR=20 tools/lab.py run play_tribe --lane N`, then `tools/detector_report.py <run>`.
~ Inferred: each game's own NPC tribes gather and spend (the host's are not mirrored as food), the same class as BUG-0572
(food not shared / applied) for the NPC tribes; what a player sees of it (raids, gifts, the NPC tribe's growth) is not known.

## Root cause
* Observed (lab 20261105-000612, fix off): the host's AddFood of +37 and -20 on an NPC village (107, then 87 food)
  left the guest's copy at 80 (its own count from the save and its own gathering); nothing in the mod sent an NPC
  tribe's food (only the player tribe's, res.*).
* Inferred: a guest's NPC villages are mirrors of the host's members, so its own game's gathering and spending for
  them never matches the host's.

## Fix
- Added the `tribe_food` world-state sync row in `mods/coop/wsync.cpp` (`97006ffa`) so the host syncs NPC tribe food counts (`cGameBundleContainer+0x20C`) to guests.
- Switch: `wsync.tribe_food` (later retired in 0.7.15 under BUG-1138).
- Verification scope: live SPORE-lab OFF-twin FAIL (`out/lab/20261105-000612`) and ON PASS (`out/lab/20261105-000745`).

## Verification
Lab: tribe_npc_food FAIL with `SPORE_FIX_OFF=wsync.tribe_food` out/lab/20261105-000612 (the guest stayed at 80
while the host had 107, then 87), PASS out/lab/20261105-000745 (107 / 107 and 87 / 87 within 10 s, the same 10 s
later).

## History
- 2026-11-04: opened.
- 2026-11-05: fixed by the W1 row tribe_food (fix/w43-crashes).
- 2026-11-05: released in 0.7.7.
- 2026-11-15: switch `wsync.tribe_food` retired in 0.7.15 (B1, BUG-1138): the old code path is gone, FAIL run 20261105-000612:tribe_npc_food on record; its test runs PASS-only.
