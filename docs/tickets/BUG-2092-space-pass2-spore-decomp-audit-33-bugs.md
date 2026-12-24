---
id: BUG-2092
title: space: fix 33 Space Stage, Missions, Diplomacy, Allies, Eco, Badges, Squadron, and Space Rivals bugs from Pass 2 audit
status: fixed
kind: bug
stage: Space
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (#302 P0 #1, #311 P0 #1, #278 P1 #14..#27, #302 P1 #1..#14, #303 P1 #6/#9, #320 P1 #3a/#3b, #278 P2 #3..#5, #302 P2 #1..#4, #303 P2 #3, #311 P2 #1, #320 P2 #3)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: 4f23bb5e 45f0b6fa 5ff0f711
tests: make test, make test-win, space_coop, rivals_space
signature:
docs:
related: BUG-1550, BUG-1637, BUG-1881, BUG-2048, BUG-2060, BUG-2061, BUG-2085
---

## Report
Pass 2 deep cross-auditing uncovered 33 confirmed Space Stage bugs across Core, Missions, Terraforming, Trade, Diplomacy, Allies, Eco, Badges, Squadron, Finale, and Space Rivals (including 2 P0 critical bugs):
- `#302 P0 #1`: `h_PlaceBldg` / `PO_BUILDING` sent `health = 10000.0f` as `q.scale`, which the receiver's `q.scale > 100.f` check rejected, silently dropping 100% of Space Colony Buildings (Bio-Protector, Bio-Stabilizer, Spice Storage, Loyalty Booster, Embassy, Wildlife Sanctuary).
- `#311 P0 #1`: `space_allies.cpp::save_game_before` unapplied a landed partner mirror planet without registering a `savestrip::add_filter`, baking live mirror nouns carrying deleted `m.pol` into `.spo` while `stars.db` held the reverted record (permanent save corruption / reload crash).
- 25 P1 & 6 P2 bugs: `squadron` `RemovePoliticalID` (`0x01001700`) on posse cap, dynamic `cSpatialObject` resolution instead of hardcoded `kLoco = 0x34`, `run_outside_frame` deferral for `guest_state`/`guest_fire`, `PLAYER_STATE` eviction + ammo refill + `show=0` on `g_fx_tools`; `TFX_ABDUCT` (`RemoveArtifact` off-planet) & `TFX_DROP_CARGO` persistence; off-planet `SW_MONOLITH` `mPlanetsToUplift (+0xDC)` + star flag `0x08` and `K_PLACE_OBJECT` `rec+0x134` persistence; `TFX_MIND_ERASE` amnesia bubbles (`+0x2B8`) & panic clear; `SW_BUSTER_FIN` moon destruction; Space `.adventure` DBPF transfer before `Accept`; `space_badges` `ShowBadgeCard` (`0x00FE3CC0`), `mMaxPosseSize` (`+0x124C`), `CalcMaxTravelDistance()`, and Space palettes 4 & 6 refresh; `space_diplomacy` `K_TRADE_ROUTE` `[0..100]` progress range + rejected buyout reset, early `h_CommAction` GD-47 blocks, `K_STAR_OWNER` spice drain / surviving-colony sync (Guardrail #5: never blind `CaptureSystem`), and unconditional mirror skip in `h_Attitude`/`h_Break`; `space_allies` all 7 `cRaidEvent` IDs, AI target block, `cCityData` `mSummary`/`mOrnaments` sync, and detached `cCivData*` heap cleanup; `space_eco` `planet` param + plant eradication (`0x00BBC6B0`) + off-planet Wildlife Sanctuary `rec+0x134` erase via `0x00B8E690` (Guardrail #5); `space_finale::has_drive()` Drive 1-5 support; `SW_GENESIS` & `apply_terra` N-times diplomacy fix & `mType` update; `space_trade` 99-stack overflow handling; `cToolObject`/`cVehicle` `off == 0x508` damage sync; Space Rivals `PO_UBER_TURRET` ownership (incl. `Planet_Enter` restamp) & `g_placeEmbassy` isolation; `BUG-1637` `OnAccept` starter tools, `replay_raider_rally` 5 initializers, Missionista (`0x0E`) & Protector (`0x12`) badge accuracy, `mTutorialMissionStates (+0x5C)`, `cMissionTerraform` Phase 3, `IsUpgradedTool` siblings, `mpParentMission`, `BUG-2048` `mTotalNumKillsNeeded`, jump/finale/rescue overlay & modal guards, deferred `end_down` death sequence, `space_rivalry` posse UFO `mUFOType == 3`, and `space_rivals` R7 notice / `GuestEmigMachine` idle / `emp+0xD8 = -1` + `0x55BD8F7` (Guardrail #6).

## Root cause
Mismatched health-vs-scale validation bounds, missing `savestrip::add_filter` for unapplied mirror planets, hardcoded offsets (`0x34`, Drive 1 `0x2569FAE8`, `[0..1]` progress), direct `Present()` mutations, and off-planet record omissions.

## Fix
Implemented all 33 fixes across `spacecoop.cpp`, `spacecoop_terra.cpp`, `spacecoop_jump.cpp`, `spacecoop_rescue.cpp`, `space_allies.cpp`, `space_badges.cpp`, `space_contracts.cpp`, `space_diplomacy.cpp`, `space_eco.cpp`, `space_finale.cpp`, `space_rivalry.cpp`, `space_rivals.cpp`, `space_rivals_logic.h`, `space_trade.cpp`, `space_logic.h`, and `squadron.cpp`; updated `tools/tests/coop_rivals_space.py` for GD-41 allied Protect + dynamic Chronicle pre-totals (`5ff0f711`); added unit tests in `tests/space_tests.cpp` and `tests/rivals_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `space_coop` (`out/lab/20261224-151259`) and `rivals_space` (`out/lab/20261224-152527`) (0 hook errors, 0 faults).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Space lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `4f23bb5e`, `45f0b6fa`, and `5ff0f711`.
- 2026-12-24: released in 0.8.12.
