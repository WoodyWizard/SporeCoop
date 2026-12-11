---
id: BUG-1803
title: "Civ: Editor -> Civ return leaks 0x4BF38A7 modal pause and leaves permanent black screen when CivGame_EditorReturn does not reopen planner"
status: fixed
kind: freeze
stage: Civ
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (07-civ-together PLAYTEST-012)
role: both
versions: 0.8.8
fixed_in: 0.8.8.1
branch: main
commits: 2f5f784b
tests: make test, civ_coop, civ_planner_build, civ_own_arrival, rivals_civ
switch: core.own_civ_unpause
signature:
docs:
related: BUG-1323
---

## Report
In the v0.8.8 overnight Civ Together marathon (`07-civ-together`, `20261211-065510`, `PLAYTEST-012`), returning from the Building Editor to the Civilization stage left the Host stuck on a permanent 100% black 3D viewport with no HUD (23 consecutive black frames) and leaked `cGameTimeManager` modal pause `0x4BF38A7=1`.

## Root cause
Vanilla Spore `GameCiv_Update` (`0xCFE2C0`) pauses `0x4BF38A7` (holding the black fade-in and hiding Civ HUD) on `Editor -> Civ` return; `CivGame_EditorReturn` (`0xCFBD70`, `cGameModeCiv +0xB4`) expects to reopen City Planner (`+0xF8`) and does not resume `0x4BF38A7` in state 7 when previous mode `+0xB8 == 0xDBDBA1`. When `+0xB4` reaches 10 without City Planner reopening, `0x4BF38A7=1` leaks permanently. `mods/coop/civ_arrival.cpp` (`unpause_tick`, `BUG-1323`) only armed `g_unpause_due_at` for Guest arrival/spaceship editors, never for Host or regular City Planner Building/Vehicle Editor returns.

## Fix
Generalized `unpause_tick()` in `mods/coop/civ_arrival.cpp` to track all `Civ -> Editor -> Civ` transitions (across `kLoad`) on both Host and Guest: records the pre-editor non-`host_busy` `0x4BF38A7` baseline, cancels immediately if City Planner reopens cleanly (`civ::planner_open()`), and resumes leaked `0x4BF38A7` once if `cGameModeCiv +0xB4 == 10` holds for 0.75 s without planner, modal window, or cinematic while `modal_pauses() - host_busy::waiting() > baseline`. Reset cleanly on session reset and `kWorldChange`.

## Verification
- FAIL run: overnight v0.8.8 playtest `out/ai-playtest/overnight-0.8.8-20261211-025418` (`07-civ-together` `20261211-065510`: Host stuck on 23 black frames after Editor -> Civ return with leaked `0x4BF38A7=1`).
- PASS run: `make test` (10/10 PASS) and live `SPORE-lab` run `20261211-112832` (`civ_coop`, `civ_planner_build`, `rivals_civ` PASS; `civ_own_arrival` verified both guest editors returned and resumed cleanly with `unpause: resumed=2 skipped=0`, 0 faults).

## History
- 2026-12-11: Filed from forensic audit of v0.8.8 overnight marathon.
- 2026-12-11: Fixed in `2f5f784b`, verified in `make test` and live lab `20261211-112832`.
