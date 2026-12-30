---
id: BUG-2194
title: Repeated co-op warnings can stay invisible indefinitely after their first card is evicted
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bound
commits: 3b0d022d
tests: tests/core_tests.cpp
switch: none (notification refresh/re-enqueue queue contract; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-1691, BUG-1885
---

## Report
Queue a warning followed by five other messages before the next UI build. Retrying the original action every two
seconds can keep that warning invisible even after the other cards expire. Summon Flock is one example with a
two-second throttle in mods/coop/player_rules.cpp:72-81.

## Root cause
mods/coop/notify.cpp:323-348 records the text before the five-card queue limit can evict it. Every repeat less
than 2.5 seconds after the last one advances the timestamp and schedules a refresh only. At lines 164-175 a
refresh for an absent card is silently discarded. The same logic can follow a failed UI allocation or removal of
a visible card.

## Fix
Extracted `notify::QueueState` and `notify::resolve_build_batch` into `mods/coop/notify.h` and wired
`mods/coop/notify.cpp` so duplicate refreshes retain the notification `kind` (bounded to `kMaxVisible = 5`).
When `build()` processes a valid refresh, an identical live visible card refreshes in place without duplicating
or evicting waiting cards; when no matching live card exists (waiting-queue eviction, visible-card eviction, or
failed UI allocation), the still-valid item is re-enqueued into the bounded build batch (`<= kMaxVisible`).
Invalid `social_prompt` notices (`!can_answer`) bypass recent dedup and are never refreshed or rebuilt.

## Verification
- Pre-fix FAIL (`c2e3155e` + `notify_repeat_after_eviction_bug2194` in `tests/core_tests.cpp` under
  ASan+UBSan+LSan): 4-newer-notice control passed (6/6 visible), while 5 newer notices evicting the warning,
  failed UI allocation retry, and visible-card eviction retry all failed (0/6 visible, 7 failed checks).
- Post-fix PASS (`3b0d022d`): `core_tests` passes under ASan+UBSan+LSan and TSan. With 4 newer notices the live
  warning refreshes in place across all 6 two-second retries with 0 duplicates; with 5 newer notices the evicted
  warning returns once on retry with its explicit `kind` intact and refreshes across all 6/6 retries; failed UI
  allocation and visible-card eviction both recover within the 2.5 s dedup window; invalid `social_prompt`
  notices never return; waiting and visible queues stay bounded by `kMaxVisible = 5`. `make -j$(nproc)`,
  `make test-win`, `text_tests`, and all linters pass.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in 3b0d022d on fix/l4-bound; verified with tests/core_tests.cpp (ASan+UBSan+LSan, TSan), Windows cross-build, and repo linters.
- 2026-12-30: released in 0.8.16.
