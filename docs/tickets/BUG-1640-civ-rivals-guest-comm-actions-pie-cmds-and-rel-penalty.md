---
id: BUG-1640
title: "Civ Rivals: native comm-screen diplomacy, world-view sell/repair, trade route prompts, and host -10 guest penalty"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: Pass 2 forensic audit of FUN_00CFF010, FUN_00DCA100, 0x00cf3350, and FUN_00D01040
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: e8e76810, ef65d895
tests: civ_coop, rivals_civ, rp_rivals_planners, tests/civ_tests.cpp, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1639, BUG-1612
---

## Report
Multiple native Civilization actions work natively on Host (where `SporeApp.exe` mutates authoritative state) but fail, revert, or burn Sporebucks when performed by a Guest (or between two Guests):
1. **Hire Nation to Attack (`FUN_00CFF010` branch `-0x6ec79294` @ `0x00cff095`):** Guest burns money via `kSkDiploSpend`; recipient (Host, Guest 2, or NPC) gets 0 Sporebucks and hired NPC never receives attack target `+0x460` or `0x0526E512`.
2. **Accept NPC diplomacy offers (`-0x186886f9` +4000 cut trade, `-0x60f00b35` +2000 ally & attack, `-0x2af5e593`, `0x24e1525d`):** Guest `AddMoney` is blocked by `guest_income_blocked` (`civ.cpp:1450`), trade routes and relations revert on Host; `h_CivAI` (`civ_rivals.cpp:1585`) still runs NPC AI locally on Guests, generating phantom NPC comm popups.
3. **Accept NPC Surrender (`0x3ef09234` @ `0x00cff840`):** `h_Capture` (`civ.cpp:1653`) returns `0` immediately on Guests without relaying to Host, so Guests can never accept an NPC surrender.
4. **Guest -> NPC comm-screen diplomacy (Compliment `0x0526E4E5`, Gift `0x0526E4F2`, Insult `0x0526E4FE`, Threaten `0x0526E50E`, City-Buy negotiation `0x0526E4F5`/`0x0526E50A` & Reject `FUN_00bf0600`):** Local-only on Guests, wiped by Host's `SK_NPC_RELS`, awarding 0 diplomacy/alliance influence (whereas Host earns influence via `host_sync_native_diplomacy` `civ_rivals.cpp:2154-2173`).
5. **World-view pie commands (`0x00cf3350`):** `CitySellBuilding` (`0x037EAF27`) outside City Planner is unhooked and reverts with 0 refund on Guests; Turret Repair (`0x039A6152`) is unhooked and burns Guest's Sporebucks via `kSkDiploSpend` while turret stays damaged on Host. Pass 3 also verified legacy/layout pie commands `0x037EAF2A` (building repair, burns Guest cash), `0x037EAF2B` (demolish building, no refund), and `0x037EAF29` (`CityEditBuilding`, calls `0x005A92C0` bypassing `civ_editors.cpp` `0x00B1DE20`).
6. **Trade Route creation prompt (`CreateRoute` `0x00dca14c`) & comm callbacks (`FUN_00CFF010`):** Pops Accept/Decline dialog only on Host (`target_city->IsPlayerOwned()`), auto-deciding by NPC score for Guests. Exact comm-screen callbacks in `FUN_00CFF010` are `0xCADAC8A0` (Accept -> `*(sender_civ + 0x434) = 1`), `0x1125D6A9` (Decline -> `= 2`, both via `0x00BEF950`), and `0x6BA64250` (Dismiss pending NPC request via `0x00BF0900`).
7. **On-the-fly `-10.0` penalty between two Guests (`FUN_00D01040` in `CalculateRelationshipAbsolute` `0x00D05A60`):** Because both Guest 1 and Guest 2 have `mIsPlayer (+0x89) == 0` on Host, if Host is Allied with Guest 1 and at War with Guest 2, Spore injects `-10.0` between Neutral Guest 1 and Guest 2.

## Root cause
- Native Civ comm actions (`FUN_00CFF010`) and pie commands (`0x00cf3350`) run locally on the clicking machine; Guest-side mutations have no Host relay while `guest_flush_diplo_spend()` relays every non-planner `SpendMoney` as a bare debit (`kSkDiploSpend`).
- `h_CivAI` on Guest (`civ_rivals.cpp:1585`) only skips player nations (`pid >= 0`), leaving NPC AI active locally.
- `FUN_00D01040` treats any two `mIsPlayer == 0` civilizations as NPCs relative to Host's diplomacy.

## Fix
- Hooked `SporeCoop::CivCommAction_Apply` (`0x00CFF010`, `h_CivCommAction`) and `SporeCoop::Civ_RequestTradeRoute` (`0x00BF0470`, `h_CivRequestTrade`) in `mods/coop/civ_rivals.cpp` (with codecs `kSkCommAction = 22`, `kSkTradePrompt = 23`, `kCmdCommSurrender = 15` in `mods/coop/civ_rivals_logic.h`), relaying Guest comm-screen diplomacy, Hire Attack (`Civ_SetHiredAttackTarget`), Accept NPC Surrender, NPC offers, and Trade Route Accept/Decline prompts (`Civ_RespondTradeRoute`, `Civ_DismissPendingComm`, `City_RemoveTradeRouteByPol`), and disabling local NPC AI on Guests in `h_CivAI`.
- Hooked `SporeCoop::CivPie_HandleCommand` (`0x00CF3350`, `h_CivPieCmd`) in `mods/coop/civ.cpp` to relay Guest world-view pie commands (`0x037EAF27` sell, `0x037EAF2A` repair, `0x037EAF2B` demolish, `0x039A6152` turret repair via `kCmdPieAction = 14`, plus `0x037EAF29` edit guard) and handle `kCmdCommSurrender` in Together mode.
- Hooked `SporeCoop::RelCalc_AllyWarPenalty` (`0x00D01040`, `h_RelAllyWar`) in `mods/coop/civ_rivals.cpp` to eliminate the `-10.0` penalty between two Guests.
- Verification scope: New C++ unit test `test_comm_actions_pie_and_host_away()` in `tests/civ_rivals_tests.cpp` (`e8e76810`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `civ_coop`; `145728` `rivals_civ`, `rp_rivals_planners`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (civ_coop), out/lab/20261209-145728 (rivals_civ, rp_rivals_planners).

## History
- 2026-12-09: opened from Pass 2 forensic Civilization audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
