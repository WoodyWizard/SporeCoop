---
id: BUG-1877
title: World: editor quit skips GalaxyMenu_SimReset and slow WAN transfers saturate large static chunk window
status: fixed
kind: bug
stage: All
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, cell_coop, civ_coop, space_coop
signature:
docs:
related: BUG-0405
---

## Report
Two world-lifecycle defects remained in `mods/coop/world.cpp`:
1. `world::post_quit_to_menu()` permitted posting a quit-to-menu message directly from `modes::kEditor` / `modes::kEdit`, bypassing `GalaxyMenu_SimReset` and crashing in `cPlanet_GetPlanetType` (`0x00C70A20`) on the next load.
2. World transfers always used a fixed 600-chunk in-flight window regardless of peer RTT, causing heavy resend bursts on high-latency WAN links.

## Root cause
1. `world::post_quit_to_menu()` did not reject active editor modes before triggering the quit transition.
2. `world.cpp` applied the LAN 600-chunk window unconditionally even when measured RTT exceeded 40 ms.

## Fix
- `mods/coop/world.cpp`:
  - Guarded `post_quit_to_menu()` with `COOP_FIX("world.no_editor_quit", "BUG-1877")` to refuse direct quit transitions while in `modes::kEditor` or `modes::kEdit`.
  - Added an adaptive WAN transfer window (`24..160` chunks based on peer RTT) while preserving the `600`-chunk window on low-latency LAN (`rtt < 40 ms`).

## Verification
- no-fail-run: verified static invariants, unit tests (including `net_tests_asan` bulk transfer tests over WAN loss/latency), and live multi-stage world shares across `SPORE-lab` runs.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `cell_coop`, `civ_coop`, `space_coop` (`out/lab/20261218-213100`, `out/lab/20261218-213745`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit/ASan tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
