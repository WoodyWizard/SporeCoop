---
id: BUG-2229
title: A replacement player can inherit a previous slot warning and miss the stage compatibility notice
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-pose
commits: d1543e32
tests: tests/net_tests.cpp (test_bug2229_compat_warning_scoped_to_connection)
signature:
docs:
related: BUG-1137, BUG-1878, BUG-2224
---

## Report
The host warns about a stage-specific revision mismatch once for player A. A leaves and B joins in an unaffected
stage with the same mismatch. On entering the affected stage, neither the host's per-player callback nor the
host-generated notice for B runs if B received A's slot. The client can independently warn on a received host
pose.

## Root cause
mods/coop/net/session.cpp:1398-1428 deduplicates the host warning by slot and message family for the whole
session. The peer departure at 779-806 leaves that key intact. Lines 81 and 139 clear the list on a new session.
The host therefore conflates a repeated warning for one connection with a first warning for a different player.
The guest's own path at 1364-1394 is separate.

## Fix
Moved stage-compatibility warning suppression (`compat_warned`) from a session-wide `(id << 8) | family` vector
on `net::Session` onto `net::Peer::compat_warned` (`mods/coop/net/session.h`, `mods/coop/net/session.cpp`):
- Each host guest peer and the client's host peer track warned family IDs for the lifetime of that connection.
- Departure (`drop_peer`, `drop_told`, kick, timeout, rejoin replacement) and session end destroy the `Peer`,
  automatically forgetting the departed occupant's warned families so a replacement in slot 1 gets one host
  warning and one `MSG_NOTICE` on entering a conflicting stage.
- Unchanged peers remain suppressed on repeated stage re-entry, and the post-callback `MSG_NOTICE` send in
  `Session::stage_compat()` also checks `conn_id` and `!bye`.
- Added `test_bug2229_compat_warning_scoped_to_connection` in `tests/net_tests.cpp` covering slot 1 reuse after
  voluntary leave and kick, slot 2 control, repeat suppression for unchanged peers, and the separate guest path.

## Verification
- Pre-fix FAIL (`test_bug2229_compat_warning_scoped_to_connection` under ASan+UBSan): failed 6 assertions across
  voluntary leave and kick slot-1 reuse (`host_warns - before == 1` and `b_notices == 1` both 0), while slot-2
  control and guest-side control passed.
- Post-fix PASS (`d1543e32`): `test_bug2229_compat_warning_scoped_to_connection` passes all cases under ASan+UBSan,
  TSan, and regular `make unit-net` (8 shards + `fakepeer_check`). `make -j$(nproc)` builds with zero warnings
  (`-Werror`); `validate_tests`, `wire_golden_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`,
  `re_lint.py`, `docs_lint.py`, and `dep_cycles.py` (`net_out_edges=0`) all pass.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in d1543e32 on fix/l4-pose; verified under ASan+UBSan, TSan, unit-net, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
