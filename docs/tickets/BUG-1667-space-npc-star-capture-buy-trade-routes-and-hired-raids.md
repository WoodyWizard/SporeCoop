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
Pending.

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
