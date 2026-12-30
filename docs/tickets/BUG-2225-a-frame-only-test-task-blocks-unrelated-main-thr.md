---
id: BUG-2225
title: A frame-only test task blocks unrelated main-thread work in game-loop frame mode
status: open
kind: tooling
stage: Tools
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
Open. Separate execution eligibility from the Present guard. Keep the test-only tasks in their own queue
or reject them with a clear result when no suitable frame source exists. Never let an ineligible task
stall ordinary actions, and do not move fault tests into the window procedure.

## Verification
The isolated fixture used frame_enter, in_frame, both posting functions and pump_main_tasks with harmless
counting callbacks. A frame-only task followed by an ordinary one left both pending through 60 loop
frames. Without the frame-only entry ordinary work completed under the same loop. With Present both ran.
Resuming Present also drained the blocked pair. This did not execute a fault command or launch the game.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
