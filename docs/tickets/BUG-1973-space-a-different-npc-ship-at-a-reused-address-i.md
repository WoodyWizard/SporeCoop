---
id: BUG-1973
title: Space: a different NPC ship at a reused address inherits fleet shots and identity
status: open
kind: bug
stage: Space
reported: 2026-12-19
source: BUG-0426 follow-up on squadron.cpp and unit lifetime
role: both
versions: 0.8.8.7
fixed_in:
branch: fix/stability-dec19
commits:
tests: space_coop, space_stale
signature:
docs:
related: BUG-0426, BUG-0054, BUG-0154, BUG-0218, BUG-1730
---

## Report
The game can recycle a ship's memory before the fleet leader sends its next snapshot.
A shot addressed to the old ship can damage the replacement. On the follower, a stale
mirror can move or destroy another ship at that address.

## Root cause
The leader indexed NPCs by address and only retired addresses missing from the next
ship list. The follower checked the UFO list before using a saved pointer, but membership
does not distinguish an old UFO from its replacement. The existing serial checks for
escorts and player ships did not apply to either NPC map.

## Fix
Record each ship's serial with its fleet id. Validate the binding before combat, movement,
save filtering, tracking and teardown. Give the replacement a fresh id on the leader
and respawn a lost mirror on the follower. Removing an old binding must preserve a newer
owner of the same address. `coop.fix fleet.ship_identity off` restores address matching.

## Verification
`space_coop` uses `coop.fleet identity <id> stale` to change the serial cached by the
mod while keeping the real ship at that address. On the guest the next snapshot must
produce a fresh mirror with a different game serial. On the host the test applies a
delayed shot before the next snapshot and checks actual HP, then verifies both games
retire the old network id. This is a controlled substitution, independent of allocator timing.

## History
- 2026-12-19: opened.
