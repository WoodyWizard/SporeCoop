---
id: BUG-2235
title: Two queued F9 fallback clicks can execute the later button twice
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
related: BUG-0273, BUG-1962, BUG-2219
---

## Report
Two different F9 buttons clicked under the input lock can invoke the second action twice while losing the
first. This needs both fallback decisions to occur before their outside-frame callbacks run. Neither
widget or action has to change.

## Root cause
mods/coop/coop_ui.cpp:771-796 clears g_locked_btn when its half-second wait ends, then overwrites one
function-local static s_fn. Each queued trampoline reads the same s_fn at execution. A second click is
now accepted before the first callback runs. If the queue is late, even the captured vote generation
belongs to the later action.

## Fix
Open. Replace the shared function slot with independently owned immutable requests. Recheck the dialog
and vote generation per request, and retire each request when cancelled. Add a two-click test that drains
both callbacks together and a control with a drain between clicks.

## Verification
The real locked_click_tick ran with synthetic time and a delayed outside-frame queue. Clicking A at 1.00
s and B at 1.60 s and resolving each fallback after 0.51 s gave AB with immediate draining, BB with both
handlers drained after the second fallback. Both buttons stayed enabled and visible. No native click was
delivered. The backlog frequency in a live game was not measured.

## History
- 2026-12-29: Opened in the architecture review of main at c4c41e0d.
