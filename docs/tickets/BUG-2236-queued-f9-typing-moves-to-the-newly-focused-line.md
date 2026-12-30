---
id: BUG-2236
title: Queued F9 typing moves to the newly focused line when edit callbacks are delayed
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
related: BUG-0482, BUG-0551, BUG-1027
---

## Report
When F9 takes over typing during an input lock, clicking another edit before the outside-frame apply can
move letters from the first edit into the second. This is visible as missing input in one line and an
unexpected prefix in the next.

## Root cause
mods/coop/coop_ui.cpp:915-949 switches g_locked_edit and g_locked_text to the latest click, then appends
characters to a single shared g_typed_queue. The posted task carries no target. Lines 868-884 read the
current widget and consume the entire queue, so the unchanged-text guard compares only the latest widget.
The two edits need not share the same native object.

## Fix
Open. Associate each text batch with its edit and dialog generation. Coalesce adjacent input only for the
same target. On focus loss, preserve or deliberately discard the old batch according to the native focus
policy. Never migrate it to another widget.

## Verification
Compiled locked_edit_tick and locked_edit_apply with the production typed_text helper, two simulated
editable controls, and queued callbacks. A click followed by A in the first control, then a click
followed by B in the second, left A and B separately with an intermediate drain. Without that drain the
first control remained empty and the second held AB. No live UI, player data or actual submission was
used.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
