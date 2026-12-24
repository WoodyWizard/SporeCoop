---
id: BUG-2090
title: tribe: fix 23 Tribal Stage & Tribe Rivals bugs from Pass 2 audit plus full Tribe Rivals rare drama event parity
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (#278 P0 #1..#3, VA-P1-04, VA-P1-06, #278 P1 #1..#7, #302 P1 #22/#23/#28..#32, #311 P1 #1, #316 P1 #18, #320 P1 #4/#5, #278 P2 #1, #302 P2 #6/#8, #303 P2 #2) + Tribe Rivals rare drama parity
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: 50494f5e 71a170a9 75471767
tests: make test, make test-win, tribe_coop, rivals_tribe, rivals_tribe_abilities_pets
signature: 0x00D0FE4E
docs:
related: BUG-1548, BUG-1564, BUG-2040, BUG-2042, BUG-2057, BUG-2083
---

## Report
Pass 2 deep cross-auditing uncovered 23 confirmed Tribal Stage & Tribe Rivals bugs (including 3 P0 crash/heap-corruption bugs) plus missing Tribe Rivals rare drama event parity:
- `#278 P0 #1`: Synced/moved tool shacks left `cTribe::mToolLayout` (`+0x3B4`/`+0x404`) unreserved, causing `mSlots[-1].Clear()` heap corruption & virtual `Release()` crash in `cCommunityEditor::StartObjectPlacement` (`EP1 0x00D0FE4E`).
- `#278 P0 #2`: `ScopedTribePtr` raw-swapped `EA::AutoRefCount` `cTribe::mpLeader` (`+0x11C`) without `AddRef()` in `h_BTTick`, causing refcount underflow/UAF and Host Chieftain KO corruption if a swapped citizen died mid-tick.
- `#278 P0 #3`: Unchecked `playerTribe+0x11C` null derefs in Host Beastmaster (`HandleSimulationUpdate` `0x00CDEF00`) and Tribe->Civ graduation (`HandleUIMessage` `0x00CDBD20` cmd `0x6454B47`).
- 16 P1 & 4 P2 bugs: `ScopedSocialUi` `mFlags` offset (`+0x28` vs `+0x8C`); `TribeTheme_StopAll` on Tribal Outfitter exit & Rivals `defeat_audio_host_stop` / `theme_rivals_mask` / campfire audio isolation; `cSPCreatureBase::Write` `+0xB20` species swap & `save_start()` perspective restore; Guest fishing (`0x00D74060`) & gathering (`Actions 1 & 2`) parity; `0x0628304E` Flying Fish & `0x060B5320` Fire Bombs routing; per-player `cTribe+0x2CC` gift/Fireworks decay timers (`BT_DeliverGift` `0x00DBB7D0` + `BT_FireworksReaction` `0x00DAE910`); Fireworks `FUN_00DB3C10` & Host cast recording (unified under `player_rules::h_AbilityUse` -> `tribe::on_ability_use` in `75471767`); Together Beastmaster `h_SocialBandActivate` merge + VFX; Guest `mpTotemPole` creation & `NotifyToolSelection` (`0x00C999D0`) null guard + `BUG-2040` cleanup; Together `mbMatingAllowed (+0x3A3)` softlock fix; `ChooseNewHutModel` (`0x00C99DC0`) & `UpgradeFirepit` (`0x00C91BD0`) upgrades; Guest Chieftain 90s KO respawn (`BT_ChieftainKO_Start` `0x00DB1A30`) & KO portrait rings; damaged tool shack 75% sell refund (`0x00C9D160`); 3-wave `h_TribeTrapTrigger` & armed model state; Guest domesticated pet `.spo` leak & `DomesticateAnimal` spam; `ff_deal_hit` melee `damageType = 2`; `cTribeFoodRaidEvent` Guest blocking; symmetric `mInitialRelationship (+0x2C4)` via shared `civ_rivals::h_RelCalcAbs` -> `tribe_rivals::try_rel_calc_abs` (`75471767`); reliable full-HP repair, `domesticate_animal` cap/WalkOnly, and 10s order-guard (`0x00DA9DB0`).
- **Tribe Rivals rare drama parity**: Added fair multi-player Host+Guest targeting across `cTribeFoodRaidEvent` (`0x00D4EDD0`/`0x00D4F050`/`0x00D4F210`), `cUFOAbductionEvent`/`UFO_FOLLOW_AVATAR_Tick` (`0x00D4F8A0`/`0x00DC26B0`), and Tribal vignettes (`0x00DB60C0`/`0x00DB6530`). (`cNightPredatorEvent` `0x00D4F290` confirmed Creature-stage-only in EP1.)

## Root cause
Unreserved `mToolLayout` slots, un-refcounted `+0x11C` raw swaps, Host-only `GetPlayerTribe()`/`IsPlayerOwned()` assumptions across EP1 Tribal AI/diplomacy/drama hooks, and incomplete `save_start`/audio teardown.

## Fix
Implemented all 23 fixes + Tribe Rivals rare drama parity across `tribe.cpp`, `tribe_abilities.cpp`, `tribe_animals.cpp`, `tribe_anims.cpp`, `tribe_buildings.cpp`, `tribe_host.cpp`, `tribe_selection.cpp`, `tribe_rivals.cpp`, `tribe_rivals_logic.h`, `tribe_logic.h`, `tribe.h`, `tribe_rivals.h`, and `drama.cpp`; unified `CalculateRelationshipAbsolute` (`0x00D05A60`) and `Ability_Use` (`0x00D1E930`) single-hook delegation in `75471767`; added full regression unit tests in `tests/tribe_tests.cpp` and `tests/rivals_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `rivals_tribe` (`out/lab/20261224-151259`), `tribe_coop`, and `rivals_tribe_abilities_pets` (`out/lab/20261224-152143`) (0 hook errors, 0 faults).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Tribe lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `50494f5e`, `71a170a9`, and `75471767`.
- 2026-12-24: released in 0.8.12.
