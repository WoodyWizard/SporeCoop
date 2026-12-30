---
id: BUG-2233
title: Creature Rivals can silently omit a live guest at the world record limits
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
related: BUG-2015, BUG-2170
---

## Report
Creature Rivals reports a successful campaign save but drops the current guest's nest and species state when
its world record reaches a row or byte limit. In the byte-limit case it adds an owner marker without a
corresponding guest. Both cases are below the global 64-player limit of BUG-2170.

## Root cause
mods/coop/creature_rivals.cpp:576-614 merges current slots and historical keys into a sorted map, then
writes only its first 32 keys. A current guest sorting after those keys is skipped. At lines 660-661 the
callback ignores put_world's result before marking owners. player_store.h:487-498 returns false for both
unchanged and oversized records. A rejected record leaves the old data in place and the surrounding save has
no failure signal to roll back the changed markers.

## Fix
Open. Build a bounded snapshot with room for current slots first. Apply a documented retention rule for
offline entries. Derive markers from exactly the accepted rows and distinguish write rejection from no
change so the store can abort a failed collection. Test both limits independently.

## Verification
Local portable probe creature_caps.py compiled the production Creature load/save callbacks, owner marking
and StoreHost. With a host and 30 offline rows plus a live high-sorting guest, the guest and marker both
reloaded. One extra historical row dropped both at just 3029 bytes. In a separate boundary test with 512
relations per player, adding a guest to 16 rows grew the record from 238613 to 253527 bytes. Adding the
guest to 17 rows left it at 253527 bytes with only the new marker. All four saves returned success.
Synthetic valid histories, simulated session and disk, no claim about frequency in live campaigns.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
