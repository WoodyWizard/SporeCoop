---
id: BUG-1670
title: "Galactic Adventures Play Mode: crates/barrels/mines/grenades, 5 powerups, UncreditGoal, Captain socials/posse, Poison DoT, GA Pause/Speed, and mirror_fx unhooked"
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of cScenarioPlayMode, cScenarioPowerup, 0x00F251F0, 0x00F23BF0, 0x00F199A0, 0x00F0E900
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d2fdb736, ad3dea7d, f0db6072, c51d194c, 83de8e81, de341338
tests: tests/adventure_tests.cpp, tests/core_tests.cpp, tools/ga_lab.py
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1653
---

## Report
Seven Galactic Adventures Play Mode action clusters not covered by `BUG-1653` are completely unhooked:
1. **Destructible crates (`0x93512140`), explosive barrels (`0xA0EBD95A`), landmines (`powerup 6`), grenades (`powerup 0xd`), and 5 other destructible props (`0x00F251F0`, `0x00F249B0`, `0x00F24730`, `0x00F20DC0`, `0x00F20860`, `0x00F204F0`):** Even `hp <= 0` destruction and explosions do NOT sync because `adventure.cpp:1004, 1046` (`poll_building_deaths`) only polls `kBuildingNoun` (`0x070703B3`), whereas crates/barrels/mines have nouns `0x018C88E4` or `0x03A2511E`.
2. **All 5 powerup pickups (`ReactToPowerup` `0x00F23BF0` -> MedKit `0x00F225E0`, EnergyKit `0x00F22800`, SpeedBoost `0x00F22ED0`, DamageBoost `0x00F22C20`, ArmorBoost `0x00F22970`):** Consumed/destroyed and buffed locally only (item duplication on partner).
3. **`UncreditGoal` (`0x00F199A0`) and Goal Kind 7 (Collect) item destruction (`0x00F1F4E0` -> `0x00F19480`):** Dropping a Pick-Up goal item (`0x00F1B060`), leaving a Move-To zone (`0x00F1F81B`), or losing an Ally (`0x00F1B470`) decrements locally only while `HostJournal` is strictly monotonic; Collect goals leave collected items sitting on the partner's ground.
4. **Captain social abilities (`0x22..0x25, 0x40, 0x4c..0x4f, 0x54..0x56`, `0x00D9BBD0`/`0x00F1D310`) and GA Posse recruitment/dismissal (`0x00D542E0` / `0x00F1B470`):** `social.cpp` and `npc.cpp` posse hooks are gated on `in_creature_stage()`, so NPC friendliness and posse membership never sync.
5. **Poison Blade DoT (`0x00C20390` case 2 -> `0x00BCA980`):** Initial hit forwards via `K_HIT`, but Guest Poison DoT never starts on Host and local ticks are dropped by `damage_filter`.
6. **GA Pause (`0x2C38ABA` -> `SetState(4)`, `P`, `Esc`), GA Speed 1x/2x/3x (`0x74B6420/1/2` -> `cGameTimeManager::SetSpeed` `0x00B32560`), and Guest Abort (`SetState(6)`):** `stage_epoch::index_of(kScenario) == -1` excludes GA from `host_busy`, `adventure.cpp:951-989` ignores `SetState(4)`, `SetSpeed` has zero hooks, and `adventure.cpp:975` holds Guest Abort (`SetState(6)`).
7. **Jump Pads (`7`), Teleporters (`8`), `mirror_fx.cpp:45` (`stage_ok()` excludes `kScenario`), and non-creature spawners (`0x00F21D30`):** Sprint/voice/shield/pad/teleporter FX and posse stealth/sprint/teleport (`0x00B1F900`) are unsynced, and spawned vehicles/crates/barrels/powerups drift.

## Root cause
- `mods/coop/adventure.cpp` only hooks 4 scenario functions + `kCreatureNoun` `damage_filter` + `kBuildingNoun` death poll.
- `mods/coop/social.cpp`, `npc.cpp`, `mirror_fx.cpp`, and `host_busy.cpp` exclude `kScenario`.

## Fix
- Hooked `ScenarioPlay_UncreditGoal` (`0x00F199A0`), `ScenarioPlay_DestroyCollectedItem` (`0x00F19480`), `ScenarioPowerup_Explode` (`0x00F24730`), `ScenarioPowerup_ReactToPowerup` (`0x00F23BF0`, all 5 powerups + Jump Pads / Teleporters), `CreatureAbilityHit` (Poison Blade DoT via `tick_poison_dots()`), `CreatureSocialSuccess` (`OnBefriend`), `cPosseSimulator_AddMember` (`OnAlly`), `ScenarioPlay_OnLoseAlly`, and `GameTimeManager_SetSpeed` (`0x00B32560`, `K_TIME_SYNC` pause & 1x/2x/3x speed) in `mods/coop/adventure.cpp` and `adventure_logic.h`; extended `poll_building_deaths()` to cover destructible prop nouns `kPropNounA` (`0x018C88E4u`) / `kPropNounB` (`0x03A2511Eu`) and vehicles (`0x018C6DE8u`), and allowed Guest Abort (`4 -> 6`) in `should_hold_guest_state_ex()`.
- Fixed prop replay casts in `de341338` (`mods/coop/adventure.cpp`: `IScenarioPowerup` `0x08367427u` for `Explode`/`OpenGate`, `cSpatialObject` for `Creature_HoldObject`).
- Enabled `mirror_fx.cpp` in `kScenario` (`S_ADV = 2`, `adventure::fx_ident`/`fx_mirror`/`fx_is_leader`, `d2fdb736`), and supported GA Play Mode pause in `mods/coop/host_busy.cpp` (`83de8e81`).
- Switch: `adventure.play_full` (`mods/coop/adventure.cpp`, default on).
- Verification scope: New C++ unit tests in `tests/adventure_tests.cpp` (`ad3dea7d`) and `tests/core_tests.cpp` (`bcf3f675`) + `make test` + live GA Lab PASS (`out/ga-lab/20261209-150131` `s2_crystal_mine_combat`; `150826` `s1_quickplay_join`, `s3_mr_puzzle_gates`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/ga-lab/20261209-150131 (s2_crystal_mine_combat), out/ga-lab/20261209-150826 (s1_quickplay_join, s3_mr_puzzle_gates).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
