---
id: BUG-2052
title: core, civ: pause_guard closes Civ diplomacy screens on frame 2 and h_CityListener calls Resume 7-9x
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 325211c3 5003ba0b
tests: make test
signature:
docs:
related:
---

## Report
BUG-2034 pause_guard read [ev+0x18] (0xFFFFFFFF for CreateCivCommEvent) and auto-closed every Civ diplomacy screen on frame 2, used wrong kCityPol=0x0C, called o_CommEdExit/a_CommClose inside Present(), left 6 thread_local depth guards unregistered in CALL_GUARD_DEPTH, and civ.cpp h_CityListener called Resume(0x4BF38A7) for every enemy city on a single specialty dialog click.

## Root cause
Disassembly of cCommEvent (0x00AEA1D0), CreateCivCommEvent (0x00AEB1C0), and cCity_MessageListener (0x00BE75C0) in SporeApp.exe dc04aee5 confirmed Civ comm events store cCivilization*/cCity* at ev+0x28/ev+0x20 (not ev+0x18), cGameData::mPoliticalID is +0x30, and kSpecialtyAnswerMsg dispatches to every city before checking city == [playerCiv+0x44C].

## Fix
Resolved Civ comm liveness from ev+0x28/ev+0x20 with kCityPol=0x30 and pure helper pause_guard::should_close_civ_comm(), tracked ev pointer in g_comm_watch, deferred o_CommEdExit/a_CommClose via H->run_outside_frame, registered all 6 depth guards via CALL_GUARD_DEPTH, and gated civ.cpp h_CityListener BUG-2034 guard on city == F<void*>(pc, kCivLastCaptured). Tested under coop.fix core.no_mp_pause and core_tests.

## Verification
PASS: make test (core_tests pause_guard::should_close_civ_comm assertions + ASan/UBSan).
no-fail-run: audit regression fix verified via unit test and disassembly.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
