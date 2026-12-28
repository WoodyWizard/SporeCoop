---
id: BUG-2127
title: Space: a quick slot change can carry the old roster into the new store
status: open
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0941, BUG-1499
---

## Report
A rapid switch between two slots with the same planet name and same player can replace the second stored colony list with the first. The condition requires no intermediate observed store closure.

## Root cause
The one-second path poll in store.cpp:308-310 can leave the previous slot open across an anchor change. The new epoch imports its data at space_map.cpp:1027-1032. When the correct store opens, kept_disk.h:31-43 calls restore, which keeps existing values at space_kept.h:186-190.

## Fix
Open. Validate the current full slot key before hydration on a world change. Invalidate data hydrated from a different slot even when the planet name matches.

## Verification
Model two parsed stores with matching planet names and one shared player. Change the anchor and slot 0.2 seconds after the previous poll without an observed menu. After the later poll and save, slot two changed from planet ID 222 to 111. With a 1.2 second interval it retained 222. The slot switch timing is synthetic and its reachability in gameplay is not established.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
