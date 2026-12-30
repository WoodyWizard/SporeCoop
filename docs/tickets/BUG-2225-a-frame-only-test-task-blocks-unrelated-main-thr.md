---
id: BUG-2225
title: A frame-only test task blocks unrelated main-thread work in game-loop frame mode
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-pump
commits: cae55f73
tests: tests/pump_tests.cpp
signature:
docs:
related: BUG-0966, BUG-1016
---

## Report
A test-only frame task at the front of the SporeKit main queue can block unrelated ordinary work
indefinitely in frames=loop mode or during the game-loop fallback. This affects developer and lab runs.
The frame-only command is not part of normal co-op play.

## Root cause
sporekit/console.cpp:35-43 puts the frame-only task in the same FIFO as ordinary main-thread work. Lines
185-195 return from the whole pump when the front task needs a frame and in_frame() is false.
sporekit/d3d9hook.cpp:688-693,728-730,870-873 enters a loop frame and pumps main tasks, but in_frame() at
1338 reports only the Present path. sporekit/commands.cpp:1146-1155 registers a test command using this
flag. Its queueing occurs at sporekit/console.cpp:494-497 and 656-659.

## Fix
Added `sk::pop_next_main_task()` in `sporekit/task_queue_logic.h` and wired `pump_main_tasks()` in
`sporekit/console.cpp` to pop the first eligible task instead of aborting the whole pump when the head
is `frame_only` and `!in_frame()`. Ordinary main-thread tasks now advance in FIFO order during game-loop
frame mode and WndProc `WM_SK_PUMP`, while `frame_only` test tasks remain strictly blocked until
`in_frame()` becomes true (Present returns) and then execute in FIFO order. `g_tasks` and `g_out_tasks`
remain separate, and `in_frame()` semantics are unchanged.

## Verification
- Pre-fix FAIL (`d7cc4b05`, `frame_queue.py` and `tests/pump_tests.cpp` pre-fix probe under ASan+UBSan):
  Present-mode and no-frame-only loop controls passed, while `frame_only` at the head blocked ordinary
  tasks across all 60 loop frames and `WM_SK_PUMP` (`regular_calls=0`, `remaining=2`).
- Post-fix PASS (`cae55f73`): `tests/pump_tests.cpp` passes under ASan+UBSan+LSan and TSan: ordinary
  tasks advance in FIFO order past waiting `frame_only` heads across 60 loop frames and WndProc
  `WM_SK_PUMP`, `frame_only` tasks never run outside Present and drain once in FIFO order when Present
  returns, and Present-mode combined FIFO order is preserved. `make -j$(nproc) sporekit coop loader`,
  `make unit-cpp`, `tools/ratchet_lint.py`, and `tools/labimpact.py --check` all pass.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in cae55f73 on fix/l3-pump; verified with tests/pump_tests.cpp (ASan+UBSan+LSan, TSan), make unit-cpp, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
