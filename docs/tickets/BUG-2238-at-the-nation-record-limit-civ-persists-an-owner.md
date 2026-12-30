---
id: BUG-2238
title: At the nation record limit Civ persists an owner marker without the matching claim
status: open
kind: bug
stage: Civ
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
related: BUG-1581, BUG-2232, BUG-2233
---

## Report
A successful host save can persist a civ.rivals_nation owner marker while omitting that player's claim from
civ.rivals_nations. This occurs with 32 existing keys and a new guest whose key sorts after them. It does not
require 33 simultaneously connected players.

## Root cause
mods/coop/civ_rivals_logic.h:218-236 keeps NationMemory by player key. civ_rivals.cpp:2302-2309 merges persisted
keys with those already present. The v1 codec at civ_rivals_logic.h:2783-2805 takes at most the first 32 keys in
map order for the claim and its specialty masks. civ_rivals.cpp:2326-2335 independently derives markers from
every unbounded input key.

## Fix
Open. Choose a single retained set before encoding and marking ownership. Prioritize live assignments, define
retention for historical entries and preserve alignment of specialty masks. Cover a new key on either side of
the cutoff, a reconnect and an intentional deletion.

## Verification
Local civ_claims.py compiled the real StoreHost, host save and load functions, codec and marker writer. After
save and reparse with 31 historical keys the guest had both claim and marker. With 32 only the marker remained.
Session, mode and disk were fixtures. The maximum organic number of historical keys in a game was not measured.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
