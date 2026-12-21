---
id: BUG-0899
title: Friendly fire in Cell, Tribe and Civilization (all.friendly_fire covers the Creature stage only)
status: fixed
kind: feature
stage: All
reported: 2026-11-10
source: plan-0.7.12 F3 (BUG-0768 follow-up)
role: 
versions: 
fixed_in: 0.7.99
branch: rel/0.7.99
commits: 75a6caea, b883f0fc, 46dab65a, 6f2eae1b
tests: ff_cell, ff_cell_off, ff_tribe, ff_tribe_off, ff_civ, ff_civ_off
signature:
docs:
related:
switch: cell.friendly_fire, tribe.friendly_fire, civ.friendly_fire
---

## Report
The approved F3 table of docs/plan-0.7.12.md has "Friendly fire: players can hurt each other (Cell, Creature, Tribe,
Civ)", default off. BUG-0768 made it a session setting (`all.friendly_fire`) and wired the Creature stage only.

## Root cause
How players are kept from hurting each other today (read in the code, 2026-11-10, feat/w46-settings-all):
* Cell: cellsync.cpp h_Pair skips every pair with a puppet (`g_pairs_skipped`): no bite, eat or swallow between a
  player's cell and a partner's puppet; poison and electric products on puppets are counted, never applied
  (own_product / note_foreign_hit). Each machine decides only its own cell's damage, so a hit on a partner needs a new
  message to the owner (like the Creature MSG_DAMAGE path) and the pair hook must let avatar-puppet pairs through.
* Tribe: every player's members belong to the host's one player tribe (`player_tribe()`), so the game's own AI and
  orders never attack them; h_CitizenTD only sees blows the game decides. Needs a hostile identity per owner (a tribe
  or relation per player) or a forced attack order plus a damage path.
* Civ: all players' vehicles and cities share the player's political id: the game's weapons never target them (as in
  Space, where the rivals mode gives a war partner's puppet kEnemyPol 0xFFFFFFFF: space_rivalry.cpp puppets_tick, the
  model to follow).

## Fix
- Extended the `all.friendly_fire` session setting across Cell (`mods/coop/cell_logic.h`, `cellsync.cpp`, `cellsync_combat.cpp`, `cellsync_tiles.cpp`), Tribe (`mods/coop/tribe.cpp`), and Civ (`mods/coop/civ.cpp`, `civ_host.cpp`, `civ_logic.h`, `civ_shots.cpp`), plus `ChooseInputActionID` override in `data/symbols/overrides_dc04aee5.sym` (`75a6caea`, `b883f0fc`, `46dab65a`, `6f2eae1b`).
- Switches: `cell.friendly_fire`, `tribe.friendly_fire`, `civ.friendly_fire`.
- Verification scope: live SPORE-lab ON PASS (`out/lab/20261124-160551` `ff_cell`, `20261124-152417` `ff_tribe`, `20261124-155436` `ff_civ`) and OFF-twin FAIL (`out/lab/20261124-161419`).

## Verification
PASS: out/lab/20261124-160551 (ff_cell), out/lab/20261124-152417 (ff_tribe), out/lab/20261124-155436 (ff_civ), all 0 faults.
FAIL: out/lab/20261124-161419 (ff_cell_off, ff_tribe_off, ff_civ_off all fail on their target checks).

## History
- 2026-11-10: opened (BUG-0768 follow-up); for the 0.7.13 plan.
- 2026-11-11: the owner decided: friendly fire in Rivals must work in every stage (required); done with Rivals 0.8, docs/11-rivals.md#rivals-friendly-fire-all-stages.
- 2026-11-24: released in 0.7.99.
