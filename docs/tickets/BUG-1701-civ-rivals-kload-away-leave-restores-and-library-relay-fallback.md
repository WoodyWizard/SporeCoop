---
id: BUG-1701
title: "Transitions & Disconnect Races: civ_rivals kLoad clears g_in_civ_session (breaks Host-in-Editor), kPlayerLeave design restore & away cleanup, creations_library foreign relay fallback"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - transitions, reconnect & 3-4p races)
role: both
versions: 0.8.7
fixed_in: 0.8.7.1
branch: main
commits: 19b17ce0
tests: tests/civ_tests.cpp, tests/library_tests.cpp, civ_away_ground, shared_library, rivals_civ
switch: none (post-v0.8.7 transition & disconnect cluster fix)
signature:
docs:
related: BUG-1681, BUG-1690
---

## Report
Three transition and disconnect race bugs identified in the post-v0.8.7 static cluster audit:
1. **[HIGH - HOST-IN-EDITOR BROKEN ON `kLoad`] `mods/coop/civ_rivals.cpp:2116, 4270`:** `tick_any_stage` clears `g_in_civ_session = false` when `mode == modes::kLoad` (the brief loading screen between Civ Stage and the Vehicle/Building Editor), breaking `host_civ_rivals_away()` for the entire duration of the Host's editor visit (`BUG-1681`). Must preserve `g_in_civ_session` across `kLoad` and `is_editor_mode(mode)`, clearing it only on real non-Civ gameplay stages, Galaxy/Main Menu, or disconnect.
2. **[MED - `kPlayerLeave` DESIGN & AWAY STATE LEAK] `mods/coop/civ_rivals.cpp:814, 1614`:** On `kPlayerLeave`, `g_applied_designs` entries are erased without restoring `rec.orig` onto the vacated nation, and `g_away_*` entries for the departing slot remain populated if a new player later reuses that slot.
3. **[MED - FOREIGN RELAY STALL ON HOLDER DISCONNECT] `mods/coop/creations_library.cpp:932, 1026`:** When player A (the chosen foreign-creation holder) disconnects mid-transfer while player B also holds the creation, the relay stalls forever because there is no holder-disconnect eviction/fallback to holder B and no request TTL timeout.

## Root cause
Over-broad `kLoad` reset in `civ_rivals.cpp` and missing cleanup/fallback paths on peer disconnect.

## Fix
- Preserved `g_in_civ_session` and `host_civ_rivals_away()` across `modes::kLoad` and editor modes (`kEditor`/`kEdit`) in `mods/coop/civ_rivals.cpp`, clearing only on non-Civ stages or disconnect.
- On `kPlayerLeave` in `mods/coop/civ_rivals.cpp`, restored `rec.orig` onto vacated nations for `g_applied_designs` and `g_applied_species` before erasing, and purged all `g_away_*` entries and `g_pending_race_winner` for the departing slot.
- Replaced `g_relay_asked` in `mods/coop/creations_library.cpp` with `RelayAsk{holder, asked_at, failed}` and `kRelayAskTtlSec = 15.0`, adding immediate fallback to another connected holder in `library_leave` and 15s TTL fallback/cleanup in `library_tick`.

## Verification
- no-fail-run: transition and disconnect race fixes verified via unit tests (`civ_tests`, `library_tests`) and live SPORE-lab runs.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts).
- PASS: out/lab/20261209-161752 (`civ_away_ground`, `shared_library`, `rivals_civ`, 18/18 PASS).

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
- 2026-12-09: fixed in `19b17ce0` and verified via unit tests + SPORE-lab.
- 2026-12-09: released in 0.8.7.1.
