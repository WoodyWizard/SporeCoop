---
id: BUG-2208
title: Two food totals before guest bundle creation can report a purchase that never happened
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local module review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bal
commits: 341c9ab0
tests: tests/tribe_tests.cpp
signature:
docs:
related: BUG-0572, BUG-2069, BUG-0106
---

## Report
A guest with an empty food container receives two valid Tribe Together totals of 20 and 25 in one receive pass.
With no local action, the guest ends up with 5 and sends MSG_RES_ADD for -20 to the host. A following total of
zero instead of 25 can leave a stale 20 visible until another reconciliation.

## Root cause
mods/coop/shared.cpp:158-167 defers creation of the first bundles. The guest records the future target as synced
at 747-753. A second MSG_RES reaches 724-725 with the physical container still empty. SharedLedger::fold treats
0 minus 20 as a purchase. An increasing total schedules only the remainder. A zero total does not supersede the
stale pending callback. The tick guard at 542-543 does not guard the receive path. Guest sending at 601-625
emits the artificial spend. mods/coop/net/session.cpp:1574-1582 can receive multiple messages per frame.
BUG-2069 addresses host contributions.

## Fix
Kept `Res::synced` equal to the physical game food value while guest bundle creation (`FoodPendingKind::GuestTarget`)
is deferred in `mods/coop/shared.cpp`, updating `Res::synced` only when `food_add_task` (`apply_guest_food_deferred`)
materializes the bundles (while folding any real local gathering that happened in the meantime). Cancelled
superseded pending guest targets inside `apply_food_impl` whenever a newer `MSG_RES` resolves without deferral
(including zero, floored negative shown values, or direct application into existing bundles), and suspended
pending guest creation across same-world editor visits (re-queued on the next Tribe tick).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production shared.cpp (`tests/tribe_tests.cpp`); live Wine lab (`tribe_food_zero`, `res_away_tribe`) queued for integration pass.
switch: none (deferred guest food accounting invariant, no behavior toggle)
- Pre-fix FAIL (`3eba21a5`, ASan+UBSan `build/host/asan-ubsan/tribe_tests` `test_bug2208_guest_batched_food_totals`
  compiling production `mods/coop/shared.cpp`): 17 FAILED across batched `20 -> 25` (food 5, phantom `-20`
  spend), batched `20 -> 0` (stale bundle with 20 left behind), batched `20 -> 12`, unsent and in-flight real
  purchases under batched `20 -> 25` and `20 -> 5`, and editor visit during pending guest creation, while the
  split controls (`20 -> 25`, `20 -> 0`, `20 -> 20`) passed.
- Post-fix PASS (`341c9ab0`, ASan+UBSan `build/host/asan-ubsan/tribe_tests`): all BUG-2208 regressions and
  adjacent controls passed (`tribe_tests: all passed`), covering batched and split `20 -> 25`, `20 -> 0`,
  `20 -> 20`, and `20 -> 12`, real unsent and in-flight `-10` purchases, in-flight cancellation at zero,
  same-epoch editor suspension, and real local gathering while deferred.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and
  `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 341c9ab0 on fix/l4-bal; verified FAIL -> PASS with `tests/tribe_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
