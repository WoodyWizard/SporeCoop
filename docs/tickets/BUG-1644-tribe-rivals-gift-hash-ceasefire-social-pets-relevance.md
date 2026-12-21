---
id: BUG-1644
title: "Tribe Rivals: food gift hash mismatch (0x0530CF02 vs 0x0530CF06), gift ceasefire, concurrent music, pet PvP, and relevance"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of mods/coop/tribe*.cpp, npc.cpp, and SporeApp.exe
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 5f9bef23, ce416638, 81bb5617, c51d194c, 83de8e81, f9f4b22c
tests: rivals_tribe, rivals_tribe_abilities_pets, guest_befriend_tribe, tests/tribe_tests.cpp, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1587, BUG-1643
---

## Report
Multiple Tribe Rivals mechanics behave asymmetrically between Host and Guests:
1. **Wrong gift event hash (`tribe_rivals.cpp:152, 1084-1099`):** `kRelEventGift` is set to `0x0530CF02` (which is **RaidFood / stealing food** @ `0x00DBCEFC`), whereas real food gift baskets emit **`0x0530CF06`** (`0x00DBC23C`, `0x00DBD06A`). As a result, stealing food from NPCs grants +20 `"tribe gift"` influence while real food gift baskets grant 0 influence and fail to sync `g_npc_rels`.
2. **Food gift ceasefire & dropped baskets (`BT_GiftFood` `0x00DBC25E`, `BT_BundleNodeTick` `0x00DBCFFC`):** Host's food gift triggers ceasefire and cancels NPC combat; Guest's food gift skips the entire ceasefire block because `giver_tribe->IsPlayerOwned()` is false on Host. Dropped gift baskets picked up by NPCs credit `GetPlayerTribe()` (Host) instead of the giver.
3. **Host `RaidFood` aggression gap & Host-only hints (`tribe.cpp:820`, `tribe_rivals.cpp:809, 1101`):** Host `RaidFood` bypasses `note_pvp_aggression(0, vo)` and `kRaidFoodFloor`; main-hut protection and social-alliance hints only print when `ao == 0` / `actor == 0`.
4. **Concurrent socializing (`0x00DA187A`, `tribe.cpp:4825`):** Host has one global `[TribeGameUI + 0x50]`, so concurrent Host+Guest or Guest 1+Guest 2 performances wipe each other's `progress` (`+0x68`) to `0.0`; alliance celebration (`0x00D9CED0`) hardcodes Host.
5. **Tool-grab unstuck (`tribe.cpp:5654`), pet PvP gating (`npc.cpp:4632`), and Host-centered relevance (`coop.cpp:2901`, `npc.cpp:2930`, `worldobj.cpp:1533`):** `grab_spot_tick` only iterates `player_tribe()`; domesticated pets (`cCreatureAnimal`) have no Tribe Rivals PvP damage gate against Host; in `base_distance = Far`, moving a Guest's cursor away from their village despawns their own village pets because `gp = center` is Host's village.

## Root cause
- Event ID mismatch (`0x0530CF02` vs `0x0530CF06`), native `IsPlayerOwned()` / `GetPlayerTribe()` checks in `BT_GiftFood` and `BT_BundleNodeTick`, single global `[TribeGameUI + 0x50]`, and Host-only `player_tribe()` / `tribe::center` references.

## Fix
- Fixed `kRelEventIdGift` to `0x0530CF06u` and separated `kRelEventIdRaidFood = 0x0530CF02u` in `mods/coop/tribe_rivals_logic.h` and `mods/coop/tribe_rivals.cpp` (`h_ApplyRel`), applying PvP shield-break / aggression on Host and Guest `RaidFood`, and adding per-player `CustomOp::LocalHint` notices (`host_send_local_hint()`) for Guests on main-hut protection and social-alliance hints.
- Hooked `SporeCoop::BT_BundleNodeTick` (`0x00DBC730`), `SocialSession_Init` (`0x00DA1290`), and `Tribe_AllianceCelebration` (`0x00D9CED0`) in `mods/coop/tribe.cpp` to attribute dropped gift baskets to the Guest giver, isolate concurrent social UI progress (`g_social_snaps` in `h_BTTick`), skip Host-only celebration cutscenes for Guest alliances, and iterate all player tribes in `grab_spot_tick()`.
- Added Tribe Rivals domesticated-pet PvP damage gating in `mods/coop/npc.cpp` (`83de8e81`) and Guest-village relevance fallbacks in `mods/coop/worldobj.cpp` (`83de8e81`) and `mods/coop/coop.cpp` (`c51d194c`).
- Verification scope: New C++ unit assertions in `tests/tribe_rivals_tests.cpp` (`ce416638`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_tribe`, `guest_befriend_tribe`; `145728` `rivals_tribe_abilities_pets`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_tribe, guest_befriend_tribe), out/lab/20261209-145728 (rivals_tribe_abilities_pets).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Tribe audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
