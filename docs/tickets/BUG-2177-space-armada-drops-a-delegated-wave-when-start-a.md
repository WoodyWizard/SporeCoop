---
id: BUG-2177
title: Space Armada drops a delegated wave when START and the matching state arrive before the game callback
status: open
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: armada_batch.py (local source harness)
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
Open. Validate pending and running waves separately on state refresh. Retain the pending start
only for the same active Armada, world, contract, wave and target. Recheck this identity in the
callback. Preserve cancellation on takeover, replacement, failure and world changes. Avoid
starting a stale raid or spawning two raids when the host repeats a snapshot.

## Verification
Local `out/review-main-c4c41e0d/modules/space/armada_batch.py` and `armada_batch.log`.
The C++ harness runs the production delegation branch, contract wire encoding and decoding,
`on_message` and deferred start with transport, callback scheduling and game calls stubbed.
* START, flush, active state produced one raid and an active guest wave.
* START, failed state, flush correctly produced no raid.
* START, matching active state, flush produced zero raids and zero guest responses. With the leader
  still present, the host retained it at 180 s and scheduled retry for 185.25 s on the next tick.

No game run. Add a regression test for both delivery orders and repeat with two guests on site.

## History
- 2026-12-29: Opened after reproducing the callback ordering defect against main c4c41e0d.
