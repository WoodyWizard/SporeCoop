---
id: BUG-2144
title: Autosave announces completion before the queued save has been confirmed
status: open
kind: bug
stage: All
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
related: BUG-0864, BUG-1365, BUG-1413
---

## Report
The host feed and guest notice both say Autosave completed immediately after the engine accepts a posted
request. A request whose completion never arrives can still produce both success notices.

## Root cause
world::save_game posts a message and returns true before the game processes it (world.cpp:971-984).
autosave.cpp:76-89 treats that return as completion. The separate Clock::saved and Clock::tick logic counts
actual confirmations or a lost post after 30 seconds. Neither check gates the success message.

## Fix
Open. Announce completion once on a confirmed write for the outstanding request and corresponding world. Keep a
refused request silent, avoid success for a timed-out post and distinguish a queued request from a completed
one. Retain the existing retry path.

## Verification
In an isolated fixture use the production autosave task, tick, Clock and store timing with a fake game, clock
source, host feed and session. Trigger a milestone at two seconds and try at eight. Immediate refusal produces
zero notices. Successful posting produces one notice on each side with zero confirmations. A confirmation at
nine seconds increments the counter. With the callback omitted, at 39 seconds lost is one and confirmed is zero,
yet both success notices were already sent. No live engine timeout was induced.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
