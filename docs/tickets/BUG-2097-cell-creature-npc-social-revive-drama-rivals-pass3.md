---
id: BUG-2097
title: cell, creature: fix 40 Cell, Creature, NPC/Posse, DNA, Social, Nest, Revive, Drama, Rules, and Rivals bugs (Pass 3)
status: fixed
kind: crash
stage: Creature
reported: 2026-12-26
source: Pass 3 full-codebase audit (CC-01..CC-37, NET-16 player_rules, PRB-04 cellsync_kin/creature_rivals, PRB-08 cell_rivals/nest, PRB-12)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: 5687a32e 1244e724 8bceb885
tests: make test, make test-win, cell_coop, rivals_cell, creature, creature_revive, rivals_creature, dna_own_rejoin, own_progress_rejoin, save_hygiene
signature: 0x00D53773
docs:
related: BUG-2088, BUG-2089
---

## Report
Pass 3 auditing of Cell and Creature subsystems uncovered 40 verified bugs (including 3 P0 v0.8.12 regressions, 24 P1, and 13 P2; 1 candidate `CC-38` was rejected as a false positive):
- `CC-01` (P0, v0.8.12 regression): `npc.cpp::h_PosseOnTick` stripped alive Guest packmates every tick, preventing retail EP1 `cPosseSimulator::Update` (`0x00D537E0`) from ever promoting recruits / Summon Flock to Posse BT `0x01590888`, while `h_CreatureReturnSM` reset existing recruits to Wild BT permanently after Editor.
- `CC-02` (P0, v0.8.12 regression): `pack_save_start` omitted `g_away_pack_locals`, while `savestrip` stripped them, baking `nullptr` into `mPosseMembers (+0x5C)` and crashing deterministically at `0x00D53773` on save reload.
- `CC-03` (P0, v0.8.12 regression): `revive_logic.h::sea_monster_respawned()` tested bare `(flags_b58 & 0x800)`, which EP1 `cCreatureCamera::Update` (`0x00D2600D`) sets whenever the camera zooms in or clips terrain -> zooming in while downed cancelled rescue, deducted 20% DNA, and popped the player up alive at 1 HP.
- P1 fixes (`CC-04..28`, `NET-16`, `PRB-04`, `PRB-08`): deferred synchronous `Present()` engine calls across `nest`, `drama`, `player_rules`, `revive`, `social`, and `cell_rivals`; fixed Guest Cell `h_SoftLod` unlock masking and non-eat `DestroyCell` culling (`CC-05`); fixed Cell Rivals signed Own-Wallet DNA carryover (`CC-06`); hooked `cPosseSimulator::Shutdown` (`0x00D536E0`) to release owning Guest ring COM refs (`CC-07`); isolated `h_AllyInNeedDecide` by stimulus attacker (`CC-08`); fixed `g_dna_owed_world`, spendable-only `g_dna_refund_owed`, and kill-credit damage-type/survival guards (`CC-09..11`); preserved Guest packmate/puppet knockback via `actor::Scope` (`CC-12`); hooked `ShutdownKind` (`0x00D4D570`) and `ShutdownAllActiveEvents` (`0x00D4D670`) to preserve Guest Summon Flocks across Host death/Editor (`CC-13`); gated migration Drama theme/goal completion and Host `wire_dna == 0` payout (`CC-14`); blocked Rivals social on Epics with `tuning+0x390` fallback (`CC-15`); fixed Own Wallet pacing on Guest social wins/`K_GOAL` (`CC-16`); protected home-nest eggs against packmates/puppets/AoE (`CC-17`); fixed `guest_mating` return detection and family mate lookup (`CC-18`); prevented double `MakeExtinct` / `killed == ext_need + 1` breaking Host Extinction Goal Card (`CC-20`); fixed War cone-splash via `cCombatant::TakeDamage` (`vt+0x18`) and `kPreservedNestOwner` protection (`CC-21`); fixed `0x0A` Packmate Interact PvP cursor override + rock throwing (`kRockNoun 0x02A8FB3F`, `CC-22`); fixed stuck carried items (`CC-23`); checked unloaded herds and live eggs before planet-wide extinction (`CC-24`); fixed 3-4p Rivals catch-up unanimity, reloaded finished-stage Advance button, Chronicle tie-breaker eviction/slot-reuse, and drafted part unlock retry (`CC-25..28`); registered `CALL_GUARD_DEPTH(g_pop_depth)` and `g_awareness_creature` SEH protection (`PRB-04`).
- P2 fixes (`CC-19`, `CC-29..37`, `PRB-12`): `CanHunt` Host-social isolation, live-cell HP scaling map pruning, `lineage_cells` session reset & deferred preload, `kDnaAddSoloAway` pacing & `kMinCellSpent` clamp, `mDamageScale` normalization & `K_FRUIT_STIM` validation, egg crack states 1/2 sync, non-downed Sea Monster cooldown clear, `h_DramaUpdate` `FLT_MAX` stimulus cleanup, `mNumKillsForAngry` social fallback, and bounded `cellsync_debug` `snprintf`.

## Root cause
Over-broad Host posse/camera-flag/mating/extinct guards drifted from retail EP1 behavior; several network handlers mutated Simulator/UTFWin objects synchronously inside `Present()`; Rivals and DNA accounting omitted edge cases for unloaded herds, refunds, and 3-4p catch-up transitions.

## Fix
Implemented all 40 fixes across `cellsync*.cpp`, `cell_rivals.cpp`, `lineage_cells.cpp`, `npc.cpp`, `dna.cpp`, `social.cpp`, `nest.cpp`, `guest_mating.cpp`, `revive*.{cpp,h}`, `drama.cpp`, `player_rules.cpp`, `creature_rivals*.{cpp,h}`, and `rivals*.{cpp,h}` (`5687a32e`, `1244e724`, `8bceb885`), with regression unit tests across `tests/cell_tests.cpp`, `tests/creature_tests.cpp`, `tests/rivals_tests.cpp`, and `tests/core_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live lab tests (`cell_coop`, `rivals_cell`, `creature`, `creature_revive`, `rivals_creature`, `dna_own_rejoin`, `own_progress_rejoin`, `save_hygiene`; 0 faults, 0 hook errors).
no-fail-run: verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer suites, and live multi-instance Spore lab runs.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `5687a32e`, `1244e724`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
