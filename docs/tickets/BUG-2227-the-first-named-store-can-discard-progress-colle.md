---
id: BUG-2227
title: The first named store can discard progress collected before the first campaign save
status: open
kind: bug
stage: Creature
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
related: BUG-1469, BUG-1499, BUG-1875, BUG-2170
---

## Report
With individual progression, the host can have a valid Creature progress report before this campaign has a
resolvable store slot. If the first save opens the store, that progress can disappear from memory and from
the save. A later report may repair it, but a Save and Quit or an offline guest need not supply another
report.

## Root cause
mods/coop/own_progress.cpp:367-375,1077-1089 retains a report under the stage ID even without an open store.
On first binding, recs_load at 304-316 compares the empty g_recs_store_world with the first resolved name,
then clears all records. The registered opened callback at 365 runs before recs_save in store.cpp:383-408.
world.cpp:3454-3466 can return an empty slot key even with a known planet. The nearby history.cpp:270-281
explicitly distinguishes first binding from switching slots.

## Fix
Open. Track the originating world generation while the slot name is unresolved. Preserve matching
provisional records on the first successful binding and retain the clear-on-switch behavior. Define a merge
rule when a previously saved record also exists. Check both first tick and first save binding.

## Verification
binding.py ran host_record, recs_load, recs_save, restore_for and StoreHost with a matching place ID, empty
initial file and an in-memory commit. A 234-DNA report before first open was restorable before saving but
absent from both memory and the parsed save afterwards. Opening the slot first preserved the same report in
both places. No real save timing was measured.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
