---
id: BUG-2192
title: Turning borderless off cannot restore the window after a failed placement snapshot
status: open
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0865
---

## Report
The co-op Display setting can switch to Off while the actual window remains borderless and monitor-sized. This
needs a failed GetWindowPlacement at the first application followed by working style and position calls.

## Root cause
sporekit/focus.cpp:401-418 stores the snapshot result in have_saved but changes the window and marks applied
even if that result is false. sporekit/display_logic.h:194-206 requires both applied and have_saved for Restore.
The fallback style in focus.cpp:422-430 cannot run in this state. Later maintenance at 437-451 uses the same
condition. The co-op switch reports the desired flag at mods/coop/coop_ui.cpp:2956-2962.

## Fix
Open. Defer the initial mutation until the snapshot succeeds, or preserve a separately valid style and rectangle
fallback. Check that Off recovers after a transient failure without losing the original placement.

## Verification
Ran maintain_borderless and maintain_borderless_if_needed with production display logic and in-memory window
calls. A successful capture restored the original window once. Failing only the first capture left enabled=0,
applied=1, no borders and zero restores after another 60 successful maintenance opportunities. This tests error
handling, not the frequency of Win32 failures.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
