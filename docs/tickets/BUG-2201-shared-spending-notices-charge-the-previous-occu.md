---
id: BUG-2201
title: Shared notices attribute prior spending to the next player in the same slot
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bal
commits: 2c3e3c70
tests: tests/tribe_tests.cpp
signature:
docs:
related: BUG-0696, BUG-1885
---

## Report
When a guest leaves and a new player uses the same slot within ten seconds, a co-op notification can attribute
the departing guest's spending to the replacement. This is about the activity feed. It does not demonstrate an
incorrect monetary balance.

## Root cause
mods/coop/shared.cpp:324-347 keys a ten-second batch by slot, resource and sign, updates its name on each
contribution, and carries the old value forward. The leave handler at 484-489 erases only acknowledgements. The
join path at 422-435 resets the host sampling state but preserves outstanding notice sums. Both the host and
guests call say_cause at 740, 776 and 782.

## Fix
Added `retire_slot_causes(uint8_t id)` in `mods/coop/shared.cpp` to erase all display-only `g_cause_sums`
entries for slot `id` (both pending attribution totals and 10 s throttling timestamps) and any unsent wire
`r.causes[id]` entries without modifying `r.synced`, `r.applied`, `r.owed`, or `SharedLedger`. Invoked
`retire_slot_causes` from `shared::on_player_leave` (`shared.leave` hook and legacy hand-call) and registered
`LIFECYCLE_HOOK("shared.join_causes", lifecycle::kPlayerJoin, -50, ...)` so direct slot reuse and late
vacant-slot wire causes are also retired before a replacement occupant acts.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production shared.cpp (`tests/tribe_tests.cpp`); live Wine lab (`res_cause_floor`, `dna_notice_shared`) queued for integration pass.
switch: none (slot-retirement cleanup invariant for shared spending notice attribution)
- Pre-fix FAIL (`341c9ab0`, ASan+UBSan `build/host/asan-ubsan/tribe_tests` `test_bug2201_shared_notice_slot_reuse`
  compiling production `mods/coop/shared.cpp`): 6 FAILED across same-slot reuse within 10 s (delayed by A's
  throttle and merged into `"Second spent 100 money (shared)"`), stale host wire `r.causes` for a departed
  slot, guest observer late vacant-slot causes, and direct `kPlayerJoin` slot reuse.
- Post-fix PASS (`2c3e3c70`, ASan+UBSan `build/host/asan-ubsan/tribe_tests`): all BUG-2201 regressions and
  adjacent controls passed (`tribe_tests: all passed`), confirming A's spend never names B, B's genuine 60
  notice appears promptly, host wire causes and `host_own_cause` stay clean, different-slot control passes,
  and shared balances (`875`, `960`, observer `795`) and `SharedLedger` stay unchanged.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and
  `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 2c3e3c70 on fix/l4-bal; verified FAIL -> PASS with `tests/tribe_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
