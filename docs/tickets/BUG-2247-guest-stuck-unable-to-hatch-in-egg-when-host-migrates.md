---
id: BUG-2247
title: Guest stuck unable to hatch in egg when Host migrates nests during Guest Creature Editor
status: fixed
kind: bug
stage: Creature
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: guest
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: 8ab8be06
tests: tests/social_tests.cpp, make test
switch: nest.migrate_hatch_gate
signature: "orphaned avatar egg"
docs:
related: BUG-1604, BUG-1678
---

## Report
When Host migrates nests while Guest is in the Creature Editor (W2-34 & W2-39), Guest returns to Creature stage inside an unhatched editor egg that remains frozen forever and never hatches.

## Root cause
Verified against `SporeApp.exe` (GOG 2024 EP1 `dc04aee5`):
- `CreatureGame_AfterEditor` (`0x00D40FA0`, hiding block `0x00D410C0..0x00D411AA`) lays Guest's avatar egg (`cEgg`, noun `0x02A034CD`, `mState` `+0x1E8 == 5`, `mpToHatch` `+0x218 == av`, `mTimeToHatch` `+0x1F0`) in old `NestA->mEggs`, sets `[av+0xB58] |= 0x800`, clears `[av+0x135] = 0`, and `CreatureGame_PlaySpeciesMigrate` (`0x00D40E20`) freezes `mTimeToHatch = 0x7FFFFFFF`.
- On frame 1 back in Creature stage, both `nest.cpp` (`apply_migrate` from `g_pending_migrate`) and `wsync.cpp` (`s_nest` / `deferred_nest_join_task`) called `o_JoinNestHerd(NestB)` without checking `world::cinematic_playing()` or unhatched avatar eggs.
- Moving `avatar->mpHerd` to `NestB` orphaned the frozen egg in `NestA->mEggs`; when `CRG_SpeciesMigrate` ended and posted `0x06566531` (`0x00D43835`), Spore iterated `NestB->mEggs` (empty) and never unfroze the egg.
- In addition, `g_pending_migrate`'s 60 s TTL could expire while Guest was inside the Creature Editor.

## Fix
- Added `game::avatar_in_egg_state(...)` (pure), `game::avatar_in_egg(void* av)` (checking `+0x135 == 0` and per-frame cached `cEgg` `0x02A034CD` scan for `mState (+0x1E8) == 5 && mpToHatch (+0x218) == av`, intentionally excluding bare `+0xB58 & 0x800` used by camera proximity fade `0x00D2600D`), and `game::set_creature_visible(void* c, bool visible)` in `mods/coop/game.h` / `mods/coop/game.cpp`.
- Added `COOP_FIX("nest.migrate_hatch_gate", "BUG-2247")` (default on) and pure helpers `should_defer_nest_migrate`, `should_pause_migrate_ttl`, and `evaluate_orphaned_egg` in `mods/coop/nest.h`.
- Deferred both `nest.cpp` (`apply_migrate` and `tick`) and `wsync.cpp` (`s_nest` and `deferred_nest_join_task`) while `world::cinematic_playing() || game::avatar_in_egg(av)`, and paused `g_pending_migrate` TTL aging while in `kEditor`/`kEdit`, cinematic, or egg.
- Added defense-in-depth `orphaned_egg_tick` alongside `hatch_tick` in `mods/coop/npc.cpp`: after > 5 s stuck in egg outside cinematics, scans live `0x02A034CD` eggs for `mState == 5 && mpToHatch == av`, sets `mTimeToHatch = 1` and re-enables disabled egg herd (`+0x218 = 1`); if no matching egg exists after > 6 s while hidden, restores avatar visibility via `game::set_creature_visible(av, true)`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/social_tests.cpp` covering defer gate, TTL pause during editor/cinematic/egg, and orphaned egg unfreeze/unhide thresholds).
- Post-fix unit PASS: `make test` (`social_tests`, `npc_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W2-34 & W2-39).
- 2026-12-31: fixed in `8ab8be06` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
