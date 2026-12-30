---
id: BUG-2215
title: A temporary profile folder lookup failure can replace an existing world store with an empty snapshot
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1424, BUG-1149
---

## Report
When opening a known campaign, a transient failure resolving the profile directory can make the next
successful save discard an offline player's progress. The store can be overwritten without having read a
single byte of its prior contents.

## Root cause
mods/coop/store.cpp:52-72 returns an empty path when the profile directory is unavailable. At 254-258
read_world_cb maps an empty path to Missing. In mods/coop/player_store.h:762-795 the host opens an empty
store as if the file had never existed. The fast path at 817-826 skips a later lookup of the same slot and
after_save at 859-878 proceeds with collection. A recovered path then allows write_now in store.cpp:337-361
to replace the file.

## Fix
Open. Keep path resolution failure distinct from confirmed file absence. Return Unreadable and retry,
keeping the store closed while the profile path is unknown. Verify a normal first save into a genuinely new
slot still works.

## Verification
profile_lookup.py compiled root, file_of, read_world_cb, StoreHost and the real store codec with an
in-memory file and a simulated profile lookup. Start with one offline progress record, tick, restore
availability, tick two seconds later, add a world record during a save and parse the result. One failed path
lookup produced zero reads, a successful write and no offline record. A normal open and an independent
temporary read failure both preserved it. No profile or operating system error was exercised.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
