---
id: BUG-2089
title: creature: fix 35 Creature, NPC, Social, Nest, Revive, Drama, and Creature Rivals bugs from Pass 2 spore-decomp audit
status: fixed
kind: crash
stage: Creature
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (VA-P0-03, #316 P0 #1, VA-P1-13..VA-P1-33, #316 P1 #11..#17/#21, #319 P1 #7, VA-P2-07/#08/#10/#11, #316 P2 #7/#8)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: eaa8732b dcbb6c34
tests: make test, make test-win, creature, rivals_creature
signature: 0x00000085
docs:
related: BUG-2054, BUG-2055, BUG-2082
---

## Report
Pass 2 deep cross-auditing uncovered 35 confirmed Creature Stage, NPC/Posse, Social, Nest/Egg, Revive, Drama, and Creature Rivals bugs (including 2 P0 crash/softlock bugs):
- `VA-P0-03`: `npc.cpp::pack_save_start` stripped posse membership without a `savestrip::add_filter`, baking herdless (`mpHerd == nullptr`) wild creatures into Host/Guest `.spo` saves and crashing on `ApplyEvent` at `0x00000085`.
- `#316 P0 #1`: `nest.cpp` omitted `mpToHatch (+0x218)` / `mState == 5` filtering in `host_eggs()`, `own_family_egg()`, and `on_eat()`, prematurely hatching Guest's avatar egg during `CRG_SpeciesMigrate` and permanently softlocking Guest invisible.
- 27 P1 gameplay/Rivals/sync bugs: Rivals PvP cursor (`7` vs `0x11`) & `QueryInterface(0x17F243B)` unwrap (`VA-P1-13`); `cHerd::mDamageMultiplier` (`+0x158`) normalization (`VA-P1-14`); `PreGameModeTransition` packmate leak to Tribe (`VA-P1-15`); `set_brain_level` updating `mnMaxPosseSize` & evolution button (`VA-P1-16`); Guest `PosseSim::OnTick` + Host `0x00D53740` (`VA-P1-17`); per-owner `cRingPlacer::Place` slots (`VA-P1-18`); isolated `ALLY_IN_NEED_FIGHT_Decide` (`0x00D8F1C0`), `FIGHT_PickNearestTarget` (`0x00D65570`), and `0x00D4B810` (`VA-P1-19`, `#319 P1 #7`); Guest `MSG_DAMAGE_REQ` `0x200` reaction flags (`VA-P1-20`); `ReleaseSlot` (`0x00C15D30`) forced drop hook (`VA-P1-21`); non-3-impress species & herdless Siren-Song fallback (`VA-P1-22`); `guest_mating` `kMating` BT exit (`VA-P1-23`); Rivals Guest Siren Song parity, bitmask `guest_social_species_player`, `h_IsFriendlyNest` per-owner check, non-lethal `actor::Scope`, `h_Friendly`/`h_IsPlayerSpecies` War overrides, same-species Roar/Siren, `h_Stun`/`h_AttackTarget`/Cone-Splash PvP gates, Guest Editor `kGain` DNA, extinction `killed == ext_need`, Neutral egg-eating & `event 1/7` guards (`VA-P1-24..33`); `active_migration_goal_dna` `int32_t` read, relayed migration `GoalManager_CompleteGoal`/`SetPropThemeID`/`SetSwatch`, egg crack states `0/1/2` (`#316 P1 #11..13`); Revive normal-death cooldown clear, `cSeaMonsterEvent` hatchling loop, stale-peer `K_DOWN`/`K_GIVE_UP` livelock (`#316 P1 #14..16`); Summon Flock Posse BT isolation & Host UFO `pick_epic` Rivals family immunity (`#316 P1 #17/#21`).
- 6 P2 polish fixes: Together mate-call stimulus target, `K_FRUIT_STIM` filtering & non-stick ornaments, `h_NestHerdFor` `FUN_00D6D460` window, Rivals minimap/death/drama leaks, `PostLoad` meteor/flock audio tracking, and `AssignBabyTeacher` puppet guard.

## Root cause
Missing `savestrip` filters for suspended packmates, unfiltered avatar eggs (`mState == 5`), unisolated shared `GetPosseMembers()`/`cRingPlacer` tables across Host and Guest packmates, wrong integer-vs-float field reads, and asymmetric Rivals PvP/drama/revive gates.

## Fix
Implemented all 35 fixes across `npc.cpp`, `npc_debug.cpp`, `social.cpp`, `social_logic.h`, `nest.cpp`, `revive.cpp`, `revive_logic.h`, `drama.cpp`, `player_rules.cpp`, `creature_rivals.cpp`, `creature_rivals_logic.h`, `creature_hp.cpp`, `guest_mating.cpp`, `own_progress.cpp`, `game.cpp`, and `modes.cpp`, and addressed all adversarial review findings in `dcbb6c34`, with regression unit tests in `tests/creature_tests.cpp` and `tests/rivals_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `creature` & `rivals_creature` in `out/lab/20261224-151259` (0 faults, 0 hook errors).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Creature lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `eaa8732b` and `dcbb6c34`.
- 2026-12-24: released in 0.8.12.
