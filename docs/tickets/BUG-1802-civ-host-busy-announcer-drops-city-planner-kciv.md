---
id: BUG-1802
title: "Civ: host_busy Announcer drops City Planner (kCiv) -> Building Editor (kEditor) mode change, freezing guests for entire host editor visit"
status: fixed
kind: freeze
stage: Civ
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (08-civ-rivals-4p)
role: both
versions: 0.8.8
fixed_in: 0.8.8.1
branch: main
commits: 2f5f784b
tests: make test, core_tests, host_pause_civ, host_pause_rivals, civ_coop, rivals_civ, rp_rivals_planners
switch: core.host_busy
signature:
docs:
related: BUG-1690, BUG-1142
---

## Report
In the v0.8.8 overnight 4-player Civ Rivals marathon (`08-civ-rivals-4p`, `20261211-073640`), whenever the Host opened City Planner and then entered the Building Editor directly from the planner, all 3 Guests remained frozen (`0x4BF38A7=1`, `host city planner`) for the entire Host Building Editor visit (up to 475 s continuously, 990 s cumulative).

## Root cause
`mods/coop/host_busy.cpp` mapped both Civ City Planner (`mode=kCiv && civ::planner_open()`) and the external Building/Vehicle Editor (`mode=kEditor`) to identical `{State::Editor, why=0x0000}`. `busy_model::Announcer::step()` (`mods/coop/busy_model.h`) compared only `c.state == sent.state && c.why == sent.why` and never tracked or compared `mode` (`sent_mode`). Entering Building Editor from City Planner emitted no `MSG_HOST_BUSY`, leaving Guests' `g_view.last.mode` stuck at `modes::kCiv` and holding `civ_planner_wait` until Host returned to Civ.

## Fix
1. Added `kWhyPlanner = 1u << 9` and `Reading::planner` in `mods/coop/busy_model.h`, and tracked `sent_mode` / `pending_mode` in `Announcer` so any host `mode` transition (including `kCiv -> kEditor` with identical state/why for older peers) emits a fresh `MSG_HOST_BUSY`.
2. Updated `mods/coop/host_busy.cpp` `reading()` to set `r.planner` for in-stage City/Colony Planner, logged `mode` on send, and guarded `civ_planner_wait` in `guest_tick()` with `!g_host_away` and Host's live `PlayerState` mode (`host_live_civ`).
3. Added unit tests in `tests/core_tests.cpp` (`busy_announcer`) covering `kCiv -> kEditor` mode-change emission and `kWhyPlanner` classification.

## Verification
- FAIL run: overnight v0.8.8 playtest `out/ai-playtest/overnight-0.8.8-20261211-025418` (`08-civ-rivals-4p` `20261211-073640`: guests held in `civ_planner_wait` for 475 s during Host Building Editor).
- PASS run: `make test` (all 10 parts including ASan/UBSan `core_tests`), live `SPORE-lab` run `20261211-112832` (`civ_coop`, `civ_planner_build`, `host_pause_civ`, `host_pause_rivals`, `rivals_civ` PASS, 0 faults) and `20261211-113814` (`rp_rivals_planners` confirmed `host busy: editor (why 0200, mode 01654C04)` emitted and released cleanly).

## History
- 2026-12-11: Filed from forensic audit of v0.8.8 overnight marathon.
- 2026-12-11: Fixed in `2f5f784b`, verified in `make test` and live lab `20261211-112832` / `20261211-113814`.
