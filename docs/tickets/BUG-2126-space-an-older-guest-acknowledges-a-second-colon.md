---
id: BUG-2126
title: Space: an older guest acknowledges a second colony batch without applying it
status: open
kind: desync
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1137, BUG-1578
---

## Report
The host in 0.8.14 can accept a shorter restored roster as complete from a 0.8.13 guest. The first 200 colonies are restored normally.

## Root cause
The two versions have matching family revisions. The 0.8.13 receiver at space_map.cpp:1271 treats any later K_KEPT in the same epoch as a duplicate and returns an empty failure list. The 0.8.14 host at lines 1299-1306 assumes that reply completes its newly added batch.

## Fix
Open. Advertise a multi-batch capability and avoid replacing a longer stored roster when a peer lacks it. Provide a clear compatibility warning and cover both version combinations.

## Verification
Pair the current host handlers with the guest K_KEPT branch from 8383ab8c and the unchanged codec. For 249 IDs the simulated guest and subsequent host roster retained 200 with completion reported. Two current handlers retained 249. The 200-ID controls both passed. A separate simulation with current Session objects advertising the two versions accepted the join. No mixed live binaries were launched.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
