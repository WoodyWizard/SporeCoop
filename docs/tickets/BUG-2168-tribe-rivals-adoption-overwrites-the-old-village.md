---
id: BUG-2168
title: Tribe Rivals adoption overwrites the old village with the temporary assignment
status: open
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1500, BUG-1548, BUG-1580, BUG-2140, BUG-2150
---

## Report
In Tribe Rivals a returning guest with a changed identity first receives a new village. Using coop.store adopt to recover the old identity then reports success and removes the old owner. The next join can still select the temporary village and the original village claim can disappear entirely, even when writing to the correct slot succeeds.

## Root cause
mods/coop/player_store.h:528-542 gives precedence to source records on adoption. For village assignments, tribe_rivals.cpp:4901-4908 renames the old claim in place without removing the target's provisional claim or replacing its active village. Both rows now have the same key. store.cpp:538-543 immediately calls collect. The Tribe save callback at tribe_rivals.cpp:4872-4898 calls record_stored_assign (4469-4483), which overwrites the first matching row with the live target's village. On reconnect the reclaim loop at 4590-4603 stops at the first eligible row.

## Fix
Open. Resolve the village conflict before collecting data. Keep a single claim for the source village, rebind the live target safely or hold its temporary assignment out of subsequent saves until rebind. Preserve the original claim if transfer cannot complete. Check both claim orders, repeated saves, and a guest disconnect before reassignment.

## Verification
An isolated C++ probe used the real STORE_ADOPT_ONLY command, owner markers, feature collection, Tribe adopt, save and load callbacks, encoded and reparsed store and reclaim loop. Two eligible villages had distinct political IDs 111 and 222, separated by 200 units. The same slot stayed open throughout.

- No target assignment yielded one claim for 111 and rejoin selected 111.
- A source-first list with an inactive target kept both 111 and 222 after rekeying, selecting 111.
- With 222 live, source-first produced two claims for 222. Reversing the initial rows produced 222 then 111. Both commands returned 0, removed the original player and selected 222 on rejoin.

Session, village objects and the writer were simulated. Verify the restored village, preserved buildings and ownership after rejoining in a live game.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
