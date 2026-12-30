---
id: BUG-2177
title: Space Armada drops a delegated wave when START and the matching state arrive before the game callback
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-raid
commits: 754e2da2
tests: tests/space_tests.cpp
switch: none (unconditional pending vs running delegated wave identity validation)
signature:
docs:
related: BUG-1647, BUG-1733, BUG-1735, BUG-2099
---

## Report
In a three-player Together session, let both guests join an Armada at the host's colony while the
host stays away. Deliver the host's START and the following active contract snapshot to the leader
in one receive pass. The selected guest starts no raid and sends no status. Without a move or an
earlier contract timeout the host waits over 180 seconds before scheduling another attempt. The
same delivery pattern can recur.

## Root cause
* `mods/coop/space_contracts.cpp:1387-1406` sends `K_ARMADA_WAVE` op 1 immediately followed by
  `publish()` (`K_STATE`). Both use the reliable path in `space_ext.cpp:196-210`. A single
  `net/session.cpp:1561-1582` receive pass can process multiple datagrams.
* The guest queues a valid start at lines 1864-1885. Only the deferred callback at lines 1228-1259
  sets `g_guest_wave_cid`. Before it runs, lines 1831-1855 compare the snapshot's ID with the
  running ID (still zero) and erase `g_pending_armada` even when the pending ID and wave match.
  The callback returns at line 1232, before either success or failure reporting. The host keeps
  the delegation until the timeout at lines 1426-1432. BUG-1733 covered failure after attempting
  the raid and a guest who moved. Here the guest stayed put and never attempted the raid.

## Fix
Added portable guest delegated Armada validation and lifecycle helpers (`guest_pending_matches_contract`,
`guest_running_matches_contract`, `guest_on_state_snapshot`, `guest_on_armada_start`, `guest_on_armada_cancel`,
`guest_prepare_pending_start`, `guest_commit_started_wave`, `clear_guest_running_wave`) in
`mods/coop/space_contracts.h` and wired `mods/coop/space_contracts.cpp` to use them. `K_STATE` refreshes now
validate any running wave and any queued pending launch separately against world epoch, active Armada state,
contract ID, wave number, target planet, leader ID, and crew membership, so a matching active snapshot
batched with `K_ARMADA_WAVE` op 1 (START) in either order or repeated no longer erases `pending_armada`.
`flush_guest_armada_start` rechecks full pending identity plus Space/planet presence and host arrival takeover
at execution time, while `guest_on_armada_start` cancels stale local pending/running launches if leadership is
reassigned to another guest, and `guest_armada_active_on` validates the current world epoch.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan+LSan against the production guest wave handlers in `mods/coop/space_contracts.h` (`tests/space_tests.cpp`); live Wine lab controls (`space_contracts`, `space_armada_return`) queued for integration pass.
switch: none (unconditional pending vs running delegated wave identity validation)
- Pre-fix FAIL (`build/host/asan-ubsan/space_tests` against verbatim pre-fix guest handlers): 12 FAILED across
  batched `START -> K_STATE -> repeat K_STATE -> flush` (Order A), `K_STATE -> START -> repeat K_STATE -> flush`
  (Order B), two on-site guests batching `START + K_STATE`, host arrival takeover before flush, guest-2
  re-delegation takeover, raid start failure and guest departure after batched `START + K_STATE`, and world
  replacement after `K_STATE`, while unbatched `START -> flush -> K_STATE` and failure/replacement controls
  passed.
- Post-fix PASS (`754e2da2`): `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./build/host/asan-ubsan/space_tests`
  passed (`space_tests: all passed`) and `space_rivals_tests` passed (`801 passed, 0 failed`), verifying both
  batched delivery orders, repeat `K_STATE` / duplicate `START` idempotence, two on-site guests, host op-3 and
  arrival takeovers, guest-2 leadership takeover, `S_FAILED`/replacement/wave/target/crew mismatches, start
  failure and departure status=3 reporting, and world replacement invalidation.
- Build and lint PASS: `make -j$(nproc)` (Windows cross-build with `-Werror`, 0 warnings), `validate_tests`,
  `fixes_tests`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`,
  `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, and
  `python3 tools/refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened after reproducing the callback ordering defect against main c4c41e0d.
- 2026-12-30: Fixed in 754e2da2 on fix/l4b-raid; verified with tests/space_tests.cpp (ASan+UBSan+LSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
