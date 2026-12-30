---
id: BUG-2195
title: A covered notification expires during a long gap between frames
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bound
commits: f4aa880b
tests: tests/core_tests.cpp
switch: none (covered notification pause-time contract; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-1885, BUG-1694, BUG-2051
---

## Report
An informational co-op card hidden by a full-screen overlay can expire without becoming visible. Keep the
overlay up for eight seconds. With regular callbacks it survives. With an eight-second gap before the next
covered callback the same card disappears.

## Root cause
mods/coop/notify.h:28-30 specifies paused lifetime under cover. In mods/coop/notify.cpp:249-272 animation time
is clamped to one second and that same value is added to the birth time for a covered card. Expiry uses elapsed
wall time. The stall recovery branch is disabled while covered. Guide, History and the co-op window supply this
state at mods/coop/coop.cpp:1918-1922.

## Fix
Added `notify::CoverClock` and `notify::ToastTiming` in `mods/coop/notify.h` and wired `mods/coop/notify.cpp`
(`set_covered`, `build`, `animate`, `init`, `shutdown`, `status`). `CoverClock` tracks cumulative covered wall
time under `g_mu` independently of the 1.0 s capped animation `step`, and each card records `covered_base` at
creation (and on live refresh or uncovered stall snap). Visual age is computed as `(now - t0) - max(0,
total_covered(now) - covered_base)`, pausing only the exact covered interval in which the card existed while
keeping `social_prompt` invalidation (`!can_answer`) completely independent of visual lifetime.

## Verification
- Pre-fix FAIL (`3b0d022d` + `notify_covered_gap_bug2195` in `tests/core_tests.cpp` under ASan+UBSan+LSan):
  eighty 100 ms covered steps retained the card, while a single 8.0 s covered gap expired it (`core_tests: 8
  FAILED` across single-gap, pre-cover gap, mid-cover creation, cover-uncover gap, and covered prompt checks).
- Post-fix PASS (`f4aa880b`): `core_tests` passes under ASan+UBSan+LSan and TSan. One 8.0 s covered gap and
  eighty 100 ms covered steps produce equal remaining lifetime after uncovering (both for cards created under
  cover and cards aged 2.0 s before cover); cards created mid-coverage only pause their own existence interval;
  a cover/uncover cycle with zero intermediate animation ticks preserves the full covered duration; invalid
  `social_prompt` cards expire immediately even while covered; uncovered stall snapping and expiration behave
  unchanged. `make -j$(nproc)`, `make test-win`, `text_tests`, and all linters pass.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in f4aa880b on fix/l4-bound; verified with tests/core_tests.cpp (ASan+UBSan+LSan, TSan), Windows cross-build, and repo linters.
- 2026-12-30: released in 0.8.16.
