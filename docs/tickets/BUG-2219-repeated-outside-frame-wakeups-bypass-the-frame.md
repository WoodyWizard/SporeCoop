---
id: BUG-2219
title: Repeated outside-frame wakeups bypass the frame budget even without task requeueing
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: frame_queue.py (local model)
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
Open. Coalesce outstanding wakeups, guard against nested pumping and track an exhausted budget until the
next safe frame or game-loop boundary. Preserve the unfocused recovery path. Keep queue and wake state
consistent on an empty-to-nonempty transition during draining.

## Verification
Ran the compiled production queue with a fake 1 kHz clock and a FIFO window dispatcher. Queue 24
independent two-millisecond callbacks and deliver posted wakeups before any frame boundary. The first
dispatch stopped after four tasks. The remaining messages took the count to 24 and modeled work to 48 ms
with zero intervening frames. Coalescing just the initial messages gave four tasks and 8 ms, with 20
waiting for resume. No live frame timing was measured.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
