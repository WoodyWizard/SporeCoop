---
id: BUG-2209
title: Host can acknowledge a food contribution then discard it during an editor visit
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local module review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bal
commits: 3eba21a5
tests: tests/tribe_tests.cpp
signature:
docs:
related: BUG-0691, BUG-2069, BUG-2208
---

## Report
A host with no food bundles accepts a guest contribution of 20. If the deferred bundle creation runs while an
editor is open, the host can later acknowledge the guest sequence with a zero total and no remaining debt. This
can remove the guest's change from the ledger even though no food was added.

## Root cause
mods/coop/shared.cpp:756-783 records the sequence and calls add_counted. At 360-365 a deferred operation counts
as applied. The callback at 130-140 clears g_food_pending_active before checking the game mode. In an editor it
returns without storing the amount as owed. The guard at 542-543 now permits a later Tribe tick to send the
acknowledgement and unchanged physical total at 569-597. The world and stage epoch need not change.

## Fix
Separated host deferred Tribe food deltas (`FoodPendingKind::HostDelta`) from guest target creation in
`mods/coop/shared.cpp`, accounting accepted guest food once as applied or owed (with `owed_world` and
`owed_epoch`) before acknowledging the guest sequence. Credited `r.applied` only when `food_add_task` actually
materializes the bundles (never double-counted on retry), routed incoming `MSG_RES_ADD` received while the host
is out of stage mode or already holding `r.owed` through `add_host_owed`, suspended `HostDelta` back into
`r.owed` when `food_add_task` runs during a same-world editor visit (holding ack broadcasts until retry
completes), and cancelled pending/owed food deliberately on true world or stage-epoch changes.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production shared.cpp (`tests/tribe_tests.cpp`); live Wine lab (`res_away_tribe`, `tribe_food_zero`) queued for integration pass.
switch: none (deferred host food accounting invariant across editor visits)
- Pre-fix FAIL (`29df65b7`, ASan+UBSan `build/host/asan-ubsan/tribe_tests` `test_bug2209_host_food_editor_suspend`
  compiling production `mods/coop/shared.cpp`): 8 FAILED across editor suspension and retry (`s.sent_res.empty()`,
  `bundle.value == 20`, broadcast `v == 20`), concurrent and in-editor extra contributions (`bundle.value == 45`,
  broadcast `v == 45`), and double-counted `r.applied` causing a bogus host self-cause (`pid != 0`), while the
  normal Tribe and true world-change controls passed.
- Post-fix PASS (`3eba21a5`, ASan+UBSan `build/host/asan-ubsan/tribe_tests`): all BUG-2209 regressions and
  adjacent controls passed (`tribe_tests: all passed`), covering normal Tribe creation, editor suspension and
  retry in the same epoch, concurrent and in-editor extra contributions totaling 45 with ack 3, double editor
  retry, single host-cause accounting, failed `cTribe_AddFood` symbol non-ack, and deliberate world/epoch
  cancellation.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and
  `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 3eba21a5 on fix/l4-bal; verified FAIL -> PASS with `tests/tribe_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
