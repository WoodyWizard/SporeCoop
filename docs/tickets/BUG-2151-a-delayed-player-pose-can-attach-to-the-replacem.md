---
id: BUG-2151
title: A delayed player pose can attach to the replacement before its first fresh pose
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Isolated session review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-pose
commits: d0a070e6
tests: tests/net_tests.cpp (test_bug2151_delayed_pose_slot_reuse), tests/validate_tests.cpp (test_bug2151_downstream_generation_reset)
signature:
docs:
related: BUG-0109, BUG-0076
---

## Report
On an observing guest, a departing player's last position can populate the replacement's new buffer if that relay arrives after the slot was reassigned but before the first new pose. When the outgoing player's clock was ahead, the replacement's subsequent moves were rejected as old.

## Root cause
mods/coop/net/session.cpp:779-806 advances the host's per-link slot generation on departure. The client clears the roster entry and pose clock at 1300-1311, but only learns of a higher generation from a later pose at 1325-1336. A delayed pose from the old generation therefore passes both checks once the replacement is on the roster. The new generation resets pose_ms_ but does not reset the SnapshotBuffer in session_glue.cpp:2115-2134. That buffer was already recreated at join (1491-1502). net/interp.h:375-395 drops older sender timestamps.

## Fix
Bound observer slot generation tracking to reliable roster transitions on capable (`CAP_SEQ32` / `peer_seq32`)
links and added downstream interpolation/clock reset per confirmed slot generation change (`mods/coop/net/session.cpp`,
`mods/coop/session_glue.cpp`) without changing wire formats or breaking interoperability:
- On capable links (`p.conn.peer_seq32 && g_fix.state_roster`), the client increments `p.pose_generation[pl.id]`
  when a reliable `MSG_PLAYER_LEAVE` removes a remote occupant from `roster_`, resets `pose_ms_[id]` on leave and
  join, and accepts relayed `MSG_PLAYER_STATE` only when `generation == p.pose_generation[st.id]` (rejecting both
  delayed poses from earlier occupants and premature poses of an unannounced replacement before reliable roster
  delivery).
- On the host relay, the 4-byte generation suffix is appended only for `o->conn.peer_seq32` peers so legacy
  pre-0.8.15 hosts and observers remain wire-compatible and never drop replacement poses at `generation == 0`.
- In `mods/coop/session_glue.cpp`, added `coop_core::sync_pose_generation` and per-slot `g_remote_pose_gen`
  tracking (cleared on session end/connect and updated on join/leave) so `r.buf` (`SnapshotBuffer` and
  `ClockOffset`) resets once whenever a slot's confirmed generation advances.
- Added `test_bug2151_delayed_pose_slot_reuse` in `tests/net_tests.cpp` and
  `test_bug2151_downstream_generation_reset` in `tests/validate_tests.cpp`.

## Verification
- Pre-fix FAIL (`test_bug2151_delayed_pose_slot_reuse` under ASan+UBSan): failed with `obs.s.pose_generation(0, 2)`
  staying 0 after `PLAYER_LEAVE`, `stale_at_b == 1` on delayed A after B joins (both +120 s clock lead and synced
  clocks), B stuck at `x=111` instead of `205` with A's +120 s lead, and early B pose before `PLAYER_LEAVE(A)`
  attaching onto A (`b_on_a == 1`) and prematurely advancing `pose_generation`.
- Post-fix PASS (`d0a070e6`): `test_bug2151_delayed_pose_slot_reuse` passes all cases (A at x=111 with +120 s
  clock lead and synced clocks delivered during vacancy, after B joins, and after B moves -> 0 stale callbacks and
  B reaches 205; early B pose before `PLAYER_LEAVE(A)` and during vacancy -> 0 cross-occupant attachments and B
  reaches 205; old 0.7.2 host, authentic 0.8.14 host, old observer, and hybrid fallback -> B reaches 205; two
  observers with distinct join times across A->B->C -> independent generations 2 and 1, 0 stale callbacks, both
  reach 205 and 305). `test_bug2151_downstream_generation_reset` passes under ASan+UBSan. Full `make unit-net`,
  `make test-asan` (including `--nofix`, `--old-dbbf`, `--old-refpack`), `make test-tsan`, `make unit-fuzz`,
  `validate_tests`, `wire_golden_tests` (209 vectors, 6188 checks), `make -j$(nproc)`, `msg_manifest.py check/--self-test`,
  `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, and `dep_cycles.py` (`net_out_edges=0`) all pass.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-30: Fixed in d0a070e6 on fix/l4-pose; verified under ASan+UBSan, TSan, unit-net, fuzz, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
