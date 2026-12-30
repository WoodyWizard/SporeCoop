---
id: BUG-2219
title: Repeated outside-frame wakeups bypass the frame budget even without task requeueing
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-pump
commits: 532947c4
tests: tests/pump_tests.cpp
switch: kit.outpump
signature:
docs:
related: BUG-1878, BUG-0672, BUG-2094
---

## Report
A single burst of independent co-op callbacks can keep the main thread doing outside-frame work across
multiple 8 ms budgets without yielding to a new frame. No callback has to requeue itself or take more
than the intended slice. The player may perceive a hitch if the window loop drains the posted messages
together.

## Root cause
sporekit/console.cpp:63-70 posts WM_SK_PUMP_OUT for every enqueue. sporekit/focus.cpp:76-79 immediately
pumps each such message. sporekit/console.cpp:87-145 checks in_frame and allocates a fresh budget for
every invocation. On exhaustion it sets g_out_deferred for outside_tasks_resume, but already posted
messages can still consume further slices. The enqueue count snapshot and 8 ms limit added in BUG-1878
are local to one invocation.

## Fix
Added `sk::OutPumpState` and lock-coordinated `enqueue_outside_task()`, `pump_outside_tasks_step()`, and
`resume_outside_tasks()` in `sporekit/task_queue_logic.h` and wired `sporekit/console.cpp`,
`sporekit/core.h`, and `sporekit/d3d9hook.cpp` (under `kit.fix outpump 1`, preserving legacy repost
behavior when `kit.fix outpump 0`). Outstanding `WM_SK_PUMP_OUT` wakeups are coalesced via `wake_posted`,
nested callbacks are guarded by `pumping` (with stack-pointer SEH unwind cut-off recovery via
`outside_tasks_resume(sp)`), and cumulative per-frame work (`spent_ms` / `budget_exhausted`) enforces one
shared 8 ms budget per frame interval until reset at the next frame or game-loop boundary. Single long
jobs still make forward progress (`ran == 0`), enqueue-during-drain and empty-to-nonempty transitions
never lose a wakeup, failed `PostMessageW` recovers via `deferred`, and minimized/unfocused and resumed
window paths continue to drain through `frame_from_game_loop()` and `Present`.

## Verification
- Pre-fix FAIL (`d7cc4b05`, `frame_queue.py` and `tests/pump_tests.cpp` pre-fix probe under ASan+UBSan):
  single-wake control passed (`tasks=4`, `work_ms=8`, `pending=20`), while dispatching all 24 posted
  wakeups before a frame boundary ran all 24 tasks in 48 ms with 0 intervening frames.
- Post-fix PASS (`532947c4`): `tests/pump_tests.cpp` passes under ASan+UBSan+LSan (`detect_leaks=1`) and
  TSan: 24x2ms burst coalesces to 1 wake and runs at most 4 tasks (8 ms) even with extra injected wakeups
  and late enqueues before resume, then drains all tasks across subsequent frame boundaries; also verified
  multi-burst shared budget, single 25 ms long job forward progress, enqueue-during-drain and
  empty-to-nonempty transitions, nested reentrancy guard, SEH unwind SP cut-off recovery, Present deferral
  and minimized/unfocused/resumed recovery, null-HWND recovery, exception safety, and concurrent
  multi-threaded producer stress. `make -j$(nproc) sporekit coop loader`, `make unit-cpp`,
  `tools/ratchet_lint.py`, and `tools/labimpact.py --check` all pass.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 532947c4 on fix/l3-pump; verified with tests/pump_tests.cpp (ASan+UBSan+LSan, TSan), make unit-cpp, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
