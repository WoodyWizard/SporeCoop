---
id: BUG-2226
title: Guest DNA wallets cross save slots when the next campaign has no wallet for that player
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
related: BUG-1291, BUG-1850, BUG-2127, BUG-2134
---

## Report
Two different slots with the same planet name can reuse a guest's Creature wallet and Cell spent count. If
the second slot has no entry for this guest it can receive the first slot's data on the next save, even
before another purchase.

## Root cause
mods/coop/dna.cpp:634-675 keeps every wallet missing on the newly opened store and writes all stable entries
back. It compares the open serial but never checks whether the previous slot matches. The wallet checks at
dna_own.h:172-187,198-208 use only the place ID. For these stages modes.cpp:2165-2166,2257-2268 derives that
ID from the planet name, whereas world.cpp:3454-3466 includes the slot. The save path reaches book_load
through store.cpp:383-408 and dna.cpp:678-680.

## Fix
Open. Bind the wallet book to a verified slot and session. Preserve unsaved entries only for the same slot
or the first binding of the originating world. Clear both purses on a genuine slot switch and prevent writes
before binding.

## Verification
binding.py compiled the actual wallet handlers, DNA book, StoreHost and store codec. Start with
game1/planet.spo, guest budget 345 and Cell spending 55. Close through an unresolved tick, then save
game2/planet.spo with the same place ID. The second file contained 345 and 55. The clean control created no
copied record and initialized the player to 80 and 2. The profile and save callbacks were simulated.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
