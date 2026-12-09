---
id: BUG-1655
title: "Cell: HUD Pause (P / backtick / button) and Cellpedia/Help/Timeline pause unhooked in host_busy"
status: open
kind: desync
stage: Cell
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of SporeApp.exe (0x00E78E70, 0x00E818F0, 0x00E53640)
role: host
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1649, BUG-1142
---

## Report
In Cell Stage, when the Host presses `P`, `` ` ``, clicks the HUD Pause button (`0xD305CA84`), or opens Cellpedia / Help / Timeline (`B` / `H` / `T`), `SporeApp.exe` calls `0x00E53900` -> `0x00E53640(1, 1)` which sets `cCellGame+0x515C |= 1` (HUD pause) or `|= 2` (modal overlay), freezing Host's `SimUpdate` (`0x00E7F3A0`).
Because `host_busy.cpp:158` and `coop.cpp:1605` ONLY detect the Escape Pause Menu window (`kPauseMenuId`) and `vote.cpp:588` checks `cGameTimeManager` (unused in Cell Stage), `MSG_HOST_BUSY` is never sent. Guests keep swimming in an un-paused world with frozen Host mirrors, stalled meals, and desynced cell lifetimes.

## Root cause
- `mods/coop/host_busy.cpp:158` and `mods/coop/coop.cpp:1605` only inspect `kPauseMenuId` (`g_pause_menu_seen`) in Cell Stage and never read `cCellGame+0x515C` (`0x00E53640`).

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
