---
id: BUG-1667
title: "Space: NPC star capture/purchase (CaptureSystem/TransferStar/BuyStar), NPC trade routes, Cash Infusion, Raider Rally, and Hire Attack unsynced"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00C8D190, 0x00C8CFD0, 0x0102D1C0, 0x010393B0, 0x01037EC0, 0x01059DF5, 0x0102D0C0
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: ba7d9ab6, 476ccb62, b2d3e9d0
tests: space_coop, rivals_space, tests/space_tests.cpp, tests/space_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1646, BUG-1647, BUG-1648
---

## Report
Critical Space Stage galaxy-ownership and NPC-empire actions are completely unsynchronized:
1. **Buying an NPC star system (`FUN_0102D1C0` -> `TransferStarOwnership` `0x00C8CFD0`) and accepting military system surrender (`-0x15461D37` -> `cEmpire::CaptureSystem` `0x00C8D190`):** `space_rivals.cpp` hooks `h_CaptureSystem`/`h_TransferStar` ONLY to block attacks on protected Rivals homeworlds and never replicates ownership changes. Shared money is deducted, yet in the partner's galaxy the NPC empire still owns and defends that star forever (`space_allies.cpp:10` skips stars owned by NPCs on partner).
2. **NPC Space Trade Routes (`cSpaceTradeRouteManager`: establish `0x010393B0`, cancel `0x01038310`) and Cash Infusion (`0xDCBE1BC9` -> `0x01037EC0`):** 100% unhooked for NPC empires. Trade route lines, 0..100% progress, and Buy Star eligibility exist only locally.
3. **Raider Rally (`0xD0E48980`, `0x01059DF5` -> `CreateMission(0xBE436935)`) and Hire NPC Empire to Attack (`0x0102D0C0` -> `CreateMission(0xBBAE6B99)`):** Shared money is spent, but the summoned pirate raid / hired attack fleet mission is created only locally (`spacecoop.cpp` `h_SetState` only syncs raids on own colonies).

## Root cause
- `space_rivals.cpp` hooks `0x00C8D190` / `0x00C8CFD0` only as homeworld guards without broadcasting star-ownership transfers.
- `cSpaceTradeRouteManager` (`0x010393B0`, `0x01038310`, `0x01037EC0`) and mission spawners `0xBE436935` / `0xBBAE6B99` are unhooked.

## Fix
- Wired `h_CaptureSystem` (`0x00C8D190`) and `h_TransferStar` (`0x00C353A0`) in `mods/coop/space_rivals.cpp` (R7 capture ordering fixed in `b2d3e9d0`) plus new `SporeCoop::Space_BuyStar` (`0x0102D1C0`, `h_BuyStar`) hook in `mods/coop/space_diplomacy.cpp` to block partner mirror star transfers and broadcast star ownership changes via `K_STAR_OWNER` (`36`) (covering surrender, Buy Star, and Fanatical Frenzy `0x1CC65FA3`), while exempting internal `space_allies.cpp` mirror assignments via `star_transfer_internal_push()`.
- Hooked `SporeCoop::SpaceTradeRoute_Establish` (`0x010393B0`), `SpaceTradeRoute_Cancel` (`0x01038310`), and `SpaceTradeRoute_SetProgress` (`0x01037EC0`) in `mods/coop/space_diplomacy.cpp` to sync NPC trade routes and Cash Infusion over `K_TRADE_ROUTE` (`37`).
- Hooked `SporeCoop::Space_HireAttack` (`0x0102D0C0`, `h_HireAttack`) in `mods/coop/space_diplomacy.cpp` and intercepted Raider Rally (`0xD0E48980`) in `h_ToolHit` (`mods/coop/spacecoop.cpp`) to replicate over `K_HIRED_RAID` (`38`).
- Switch: `diplomacy.npc_actions_sync` (`mods/coop/space_diplomacy.cpp`, default on).
- Verification scope: `tests/validate_tests.cpp` manifest update (`ba7d9ab6`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`; `145728` `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
