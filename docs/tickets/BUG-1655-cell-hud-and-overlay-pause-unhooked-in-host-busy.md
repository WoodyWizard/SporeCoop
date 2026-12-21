---
id: BUG-1655
title: "Cell: HUD Pause (P / backtick / button) and Cellpedia/Help/Timeline pause unhooked in host_busy"
status: fixed
kind: desync
stage: Cell
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of SporeApp.exe (0x00E78E70, 0x00E818F0, 0x00E53640)
role: host
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 83de8e81, f9f4b22c
tests: host_pause_cell, tests/core_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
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
- Read `cCellGame+0x515C` pause bits (`& 3u`: HUD Pause bit 0 and Cellpedia/Help/Timeline modal bit 1) in `reading()` in `mods/coop/host_busy.cpp` so Host broadcasts `MSG_HOST_BUSY` and pauses Guests cleanly whenever Host pauses Cell Stage.
- Verification scope: New C++ unit test coverage in `tests/core_tests.cpp` (`bcf3f675` `busy_model` classification) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `host_pause_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (host_pause_cell).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
