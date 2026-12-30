---
id: BUG-2195
title: A covered notification expires during a long gap between frames
status: open
kind: bug
stage: All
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
related: BUG-1885, BUG-1694, BUG-2051
---

## Report
An informational co-op card hidden by a full-screen overlay can expire without becoming visible. Keep the
overlay up for eight seconds. With regular callbacks it survives. With an eight-second gap before the next
covered callback the same card disappears.

## Root cause
mods/coop/notify.h:28-30 specifies paused lifetime under cover. In mods/coop/notify.cpp:249-272 animation time
is clamped to one second and that same value is added to the birth time for a covered card. Expiry uses elapsed
wall time. The stall recovery branch is disabled while covered. Guide, History and the co-op window supply this
state at mods/coop/coop.cpp:1918-1922.

## Fix
Open. Track elapsed covered time separately from the capped animation delta. Only pause the interval in which a
card existed. Keep social prompt invalidation independent of the visual lifetime.

## Verification
Compared two eight-second periods with the same start, overlay and end state in the real show, tick, build and
animate functions with fake UI and time. Eighty 100 ms steps retained the card after uncovering. One
eight-second step while still covered removed it. No live timing was measured.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
