---
id: BUG-2248
title: Own-species Guest in Creature Together has no mates during pending migration
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: 5ccea9ea
tests: tests/creature_rivals_tests.cpp, tests/npc_tests.cpp, make test
switch: creature.together_own_mate_nest
signature: "mate_call_species_compatible"
docs:
related: BUG-1604, BUG-1678
---

## Report
In Creature Together mode, an own-species Guest cannot find or spawn mates at its home nest while a nest migration is pending (W2-27), and a Guest's mating call can trigger misleading heart FX on incompatible Host family creatures of a different species.

## Root cause
- `h_NestHerdFor` in `mods/coop/creature_rivals.cpp` (unconditionally hooked in `creature_rivals::init()`) already routed `DramaManager_Update`, `MatingCallTick`, and `MateTick` back to the player's home nest during pending migration (`BUG-1604` / `BUG-1678`), but line 3334 restricted that override strictly to `creature_rivals::active()`. In Creature Together, own-species Guests received the distant migration target `NestB`, so `DramaManager_Update` dropped local mates and refused to spawn one > 100 m from `NestB`.
- On Host, `nest.cpp` (`kKindMateCall`) spawned heart FX on Host's family members without verifying species compatibility when the calling Guest played a different species.

## Fix
- Added `COOP_FIX("creature.together_own_mate_nest", "BUG-2248")` (default on) and pure `MateNestRoute` / `select_mate_nest_route(...)` in `mods/coop/creature_rivals_logic.h`.
- Extended `h_NestHerdFor` in `mods/coop/creature_rivals.cpp` so in Creature Together (`!active()`), when `is_guest() && is_mate_caller && creations::plays_own(creations::kCreature)`, `DramaManager_Update`, `MatingCallTick`, and `MateTick` receive `game::avatar_herd()` whenever `avatar_herd()` has a nest and is closer than the native migration target (or the native result has no nest).
- Added pure `nest::mate_call_species_compatible(...)` in `mods/coop/nest.h` and guarded Host's `kKindMateCall` handler in `mods/coop/nest.cpp` so heart FX are skipped when the calling Guest's species does not match the target herd's species.
- Added unit tests in `tests/creature_rivals_tests.cpp` and `tests/npc_tests.cpp`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/creature_rivals_tests.cpp` and `tests/npc_tests.cpp`).
- Post-fix unit PASS: `make test` (`creature_rivals_tests`, `npc_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W2-27).
- 2026-12-31: fixed in `5ccea9ea` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
