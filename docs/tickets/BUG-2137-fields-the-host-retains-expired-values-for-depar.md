---
id: BUG-2137
title: Fields: the host retains expired values for departed world objects
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0422, BUG-1044
---

## Report
During a long session with object churn, the host retains obsolete field snapshots per guest until a world or player reset. This increases memory use with the number of past object identities.

## Root cause
fields.cpp:150-190 keys sent values by the full object serial, kind and field. Values aged at least four seconds always require refresh. The normal cleanup at 206 drops departed players while older entries of a connected guest remain, even after their objects disappear.

## Fix
Open. Prune expired entries after processing all kinds at a bounded cadence. Preserve full serial matching and unconditional refresh at the four-second boundary. Measure cleanup overhead with stable and changing object populations.

## Verification
In an extracted host_tick with the production codec, simulate 56 world objects with changing high serial bits every 0.5 seconds for 600 passes and three guests. The model kept 33600 entries per guest. A stable control kept 56. An isolated candidate with expiry kept 448 under churn. The emitted bytes matched the original in the tested cases. These are synthetic counts, with no measured impact on a live game yet.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
