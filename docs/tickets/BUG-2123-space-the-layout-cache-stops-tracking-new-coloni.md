---
id: BUG-2123
title: Space: the layout cache stops tracking new colonies after 200 distinct planets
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
related: BUG-1151, BUG-1578
---

## Report
Colonies above the first 200 can be saved without cities. Even one new colony can miss its layout if older colonies already occupy the cache.

## Root cause
The receiving path limits the per-player map to 200 entries in space_map.cpp:535,2282. The roster and multipart storage can handle more. Entries outside the current roster continue to occupy the cache.

## Fix
Open. Align the number of active layouts with the supported roster. Prune obsolete entries only after a complete authoritative roster and retain an explicit byte budget.

## Verification
Pass layouts through the real admission condition before running the save callback. The isolated probe persisted 200 layouts for 201 and 249 planets, and 200 for 200. Replace the full roster with a new planet in the same epoch. One colony ID and zero layouts were saved. Calling the packing helper alone bypasses this condition.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
