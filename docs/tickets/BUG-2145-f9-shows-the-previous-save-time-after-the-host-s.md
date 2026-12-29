---
id: BUG-2145
title: F9 shows the previous save time after the host switches to another slot
status: open
kind: bug
stage: UI
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0864, BUG-2127, BUG-2144
---

## Report
After the host saves one world and opens another, the F9 session line can show saved just now for the second
world before any save of it has been observed.

## Root cause
StoreHost::after_save updates a single saved_at timestamp (player_store.h:855). Closing a world and opening a
different one leaves it in place. store::since_save reads that value without a slot check (store.cpp:41).
autosave::saved_line uses it directly (autosave.cpp:162), even after the autosave clock is restarted for a new
world. coop.cpp:2516 shows this string in the session header.

## Fix
Open. Associate the last observed save with the full slot identity. Reset or hide the age when no matching save
exists for the active world. Preserve same-slot reopening and verify a save that assigns the first slot name.

## Verification
Extracted the real saved_line, tick and since_save and used StoreHost with an in-memory file provider. Save
game1/planet.spo at two seconds, close it, pass through an empty store, then open game2/planet.spo at six
seconds. The UI formatter still reported saved just now. Repeating with no save of game1 reported not saved yet.
This verifies the status string, not a screenshot, and makes no claim of a failed save.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
