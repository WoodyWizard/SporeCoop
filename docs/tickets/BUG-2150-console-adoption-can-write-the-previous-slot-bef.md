---
id: BUG-2150
title: Console adoption can write the previous slot before the next store tick
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bind
commits: 96d85c11
tests: tests/store_tests.cpp
switch: none (slot-binding guard on console adoption and test save; no runtime disable switch)
signature:
docs:
related: BUG-1499, BUG-2127, BUG-2140
---

## Report
Start with slot A open and a stored offline player. Switch the resolved key to B (same planet, another folder)
or make it temporarily unresolved. Dispatch coop.store adopt before the next store tick. A legacy Rivals handoff
can update A synchronously even though the command received B. Ordinary adoption can claim success and have its
queued write cancelled at the next tick. The test-only save command can likewise enqueue A when no slot
resolves.

## Root cause
The main command pump runs before the frame event (sporekit/d3d9hook.cpp:728-734, sdk/include/sporekit.h:208).
mods/coop/coop.cpp:3663-3669 resolves the key at command time but store.cpp:599-600 dispatches adoption without
that key. The guard at 471-475 tests the cached open store. The legacy branch at 526-533 writes it
synchronously. The save helper at 569-579 falls through to the cached store on an empty key. The later frame
refresh in coop.cpp:1323 can cancel an asynchronous write, but cannot retract a synchronous one. Unlike BUG-2140
this occurs with small valid stores and successful I/O.

## Fix
Added `pstore::StoreHost::matches_open(std::string_view)` in `mods/coop/player_store.h` to verify that a live
normalized resolved slot matches the currently open store (`open && serial && cur.world == resolved`).
Updated `mods/coop/store.cpp` so `store::command` passes `resolved_slot` into `adopt_command`, which refuses
adoption before any roster scan or feature callback whenever the resolved slot is empty or differs from the
verified open store. Updated `sub == "save"` in `store::command` to reject empty/unresolved keys before
clearing `test_hold` or collecting, and to verify `g_host.matches_open(w)` before writing. Exposed
`store::command` (excluding Windows-only `saltprobe`) under `STORE_ADOPT_ONLY` for native unit testing.

## Verification
- Pre-fix FAIL (`29df65b7`, `tests/store_tests.cpp` `test_command_slot_mismatch_bug2150` under ASan+UBSan):
  20 failures across legacy Rivals adopt before tick with slot B (`game2/planet.spo`) or empty key (returned
  `rc=0`, ran feature callbacks, wrote slot A synchronously, and mutated `rivals.state`), ordinary adopt before
  tick with slot B or empty key (returned `rc=0`, ran callbacks, mutated A, and queued stale A), and unresolved
  `coop.store save` before tick (returned `rc=0`, ran `collect`, and queued A), while matching-slot A and
  tick-B-first controls passed.
- Post-fix PASS (`96d85c11`, `tests/store_tests.cpp` under ASan+UBSan): all cases pass (`store_tests: all
  passed`), verifying zero feature callbacks and zero writes on pre-tick mismatch/unresolved adoption and
  unresolved/unreadable test saves, proper B-only updates after ticking B (same planet name in `game1/` vs
  `game2/`), scenario-mode refusal, and matching-slot A controls (normalized and raw Windows paths).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems).
- no-fail-run: live Wine lab control pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit
  test exercising production `store::command`, `adopt_command`, and `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-30: Fixed in 96d85c11 on fix/l4-bind; verified pre-fix FAIL -> post-fix PASS in `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
