---
id: BUG-2234
title: An F9 fallback click follows a reassigned row during the half-second input lock wait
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
tests: locked_ui.py (local model)
signature:
docs:
related: BUG-0273, BUG-1962, BUG-1965, BUG-2212
---

## Report
When the game holds its input lock, click an action on a dynamic Space page. If the same visible button
is assigned to a different row on the next refresh, the half-second fallback can invoke the replacement
action. No player has to disconnect. The target changes before the row callback is copied.

## Root cause
mods/coop/coop_ui.cpp:826-836 remembers the widget and its caption. At 771-796 the fallback verifies a
caption only for three fixed lobby buttons and a generation for votes. Space buttons capture a row index
at 1942-1954. Lines 3409-3419 replace actions for that index, and 4623-4628 allow a refresh every 0.25
seconds while the fallback waits 0.5 seconds. Rivals follows the same binding pattern at 1982-1991 and
3592-3604. BUG-2212 involves a gift after action capture and slot reuse, a separate timing window.

## Fix
Open. Bind the click to the displayed action identity at initial hit testing and recheck it before
scheduling and executing. Invalidate a stale click when the logical action changes, even if its button
caption is unchanged. Keep clicks working across redraws of the same row.

## Verification
The compiled locked_click_tick, Space button callback and production row assignment ran against a fake
screen, queue and clock. A click at 1.00 s on row A, replacement at 1.25 s and dispatch at 1.51 s invoked
B. Both rows had the same button caption. An unchanged row still invoked A. This checks dispatch identity
with recording actions, without a live game.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
