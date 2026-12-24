---
id: BUG-2083
title: tribe: fix 15 Tribal Stage bugs from spore-decomp audit (SocialBand UAF, Chieftain null, Beastmaster, Tools, Audio, OrderPair, AutoRefCount)
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-23
source: spore-decomp cross-audit (P0-11, P0-12, P0-13, P1-21..P1-30, P2-10, P2-12)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: de62a646 09acf295
tests: make test, tribe_coop
signature:
docs:
related: BUG-1986, BUG-2040, BUG-2041, BUG-2077
---

## Report
Cross-auditing Tribal Stage against `spore-decomp` uncovered 15 confirmed bugs:
- `P0-11`, `P0-12`, `P0-13`: `gSocialBandPool` exhaustion/UAF, `cTribe+0x11C` (`mpLeader`) null dereferences during social performance, and `cTribeUI+0x94` Beastmaster null-leader / isolation bugs.
- `P1-21`: `read_unlocked_tool_mask()` checked `val != 0` ("NEW!" star badge cleared by `ClearNodeField4` on Planner close), breaking Guest tool purchases, late-join sync, and causing badge spam.
- `P1-22` & `P1-23`: Guest Tribal Rivals social performances read Host's `cTribeModeStrategy+0xA8` (`IsObjectAllowed`), giving wrong instrument prompts; Guest NPC conquest completed Host's `cTribeToTribeMission` while Guest never unlocked conquered/allied NPC tools.
- `P1-24`, `P1-25`, `P1-26`: Stuck Tribal social music on Guest (`owner >= 8u` contradiction on NPC last-exit), concurrent isolated `SocialSession` cleanup hiding Host's live `SocialMeterUI`, and Host losing own alliance celebration/totem/tools when an NPC audience member exited last.
- `P1-27`: `SOCIAL_BAND_Activate` read Host's singleton `TribeUI+0x94` enchanted animals for Guest Rival leaders.
- `P1-28`: `tribe_selection.cpp` treated `citizen+0x629` (`cCombatant::mIsHighlighting`) as combat glow, clobbering hover highlights and spamming `a_TribeRosterPostCard`.
- `P1-29`: `OrderPair` (`NormalizePair`) asymmetry split `(npcPol, guestPol)` and `(guestPol, npcPol)` into separate relationship records.
- `P1-30`: Raw `nullptr` / vector erasure on owning `EA::AutoRefCount` fields (`cTribe+0x11C/+0x340/+0x354`, `cSPCreatureCitizen+0x1014`) permanently leaked detached/conquered citizens and `cTribe` refs.
- `P2-10` & `P2-12`: `conquer_now` checked `readable(best, 0x36C)` before reading `+0x556`; `tribe_debug.cpp` read 4-byte `eCreatureAge` (`+0xB34`) as `uint8_t`.

## Root cause
Tribal social sessions, Beastmaster lists, `mUnlockedTools` badge values, `OrderPair` canonicalization, and `EA::AutoRefCount` ownership semantics were only partially modeled before `spore-decomp`.

## Fix
1. Wave 1 (`de62a646`): Reserved `gSocialBandPool` (`0x00DA55C0`) with stable pool indices (`P0-11`), guarded `tribe+0x11C` with `ScopedTribePtr` and Action-26 chieftain check (`P0-12`), and guarded `cTribeUI+0x94` + `ReselectBT` (`0x00C04440`) + Together Beastmaster isolation (`P0-13`).
2. Wave 2 (`09acf295`):
   - Removed `&& val != 0` in `tribe_buildings.cpp::read_unlocked_tool_mask()` (`P1-21`).
   - Hooked `IsObjectAllowed` (`H->rebase(0x00CD7070u)`) / populated `mCommands` for Guest Rival tribes (`P1-22`); gated NPC mission/goal completion on Host rels and unlocked conquered/allied NPC tools for Guest Rivals (`P1-23`).
   - Hooked `SocialBand_OrderNodeDestroy` (`H->rebase(0x00DA0550u)`) to track ending session performer, guard `ScopedSocialUi`, fix `send_social_audio_prop` end delivery, and preserve Host alliance celebration (`P1-24`, `P1-25`, `P1-26`).
   - Swapped `TribeUI+0x94..+0x98` around `SOCIAL_BAND_Activate` (`H->rebase(0x00DA59A0u)`) for Rival leaders (`P1-27`).
   - Fixed `citizen+0x629` local highlight preservation and roster state tree lookup in `tribe_selection.cpp` (`P1-28`).
   - Hooked `cRelationshipManager::NormalizePair` (`H->rebase(0x00D00B60u)`) in `tribe_rivals.cpp` (`P1-29`).
   - Fixed `EA::AutoRefCount` `Release()`/`AddRef()` balance in `tribe_host.cpp`, `tribe.cpp`, and `tribe_mirrors.cpp` (`P1-30`), `skg::readable(best, 0x557)` (`P2-10`), and `F<int>(c, 0xB34)` (`P2-12`).
   - Added unit tests in `tests/tribe_tests.cpp` and `tests/tribe_rivals_tests.cpp`.

## Verification
PASS: `make test` (`tribe_tests`, `tribe_rivals_tests`, full 10-suite run) and live 2-instance lab run `out/lab/20261223-204323` (`tribe_coop` PASS in 119 s, 0 faults).
no-fail-run: engine audit fixes verified against retail EP1 disassembly, unit tests, and live `tribe_coop` run `out/lab/20261223-204323`.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `de62a646` (Wave 1) and `09acf295` (Wave 2).
- 2026-12-23: released in 0.8.11.
