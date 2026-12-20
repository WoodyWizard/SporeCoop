---
id: BUG-1973
title: Space: a different NPC ship at a reused address inherits fleet shots and identity
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: BUG-0426 follow-up on squadron.cpp and unit lifetime
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 732fe970, 8bd38c64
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

- FAIL in out/lab/20261219-145039, GOG 2024, lane 9, `fleet.ship_identity` off on
  both games. The guest reused serial 7518, the host's ship lost HP from 47.50 to
  45.00 and the old network id stayed in use.
- PASS in out/lab/20261219-145540, `space_coop`. The guest's new mirror had serial
  7520, the host's ship retained 47.50 HP and both games switched from id 1 to 2.
  Ordinary shots in both directions still worked. Both games reported zero faults.
- PASS in out/lab/20261219-145540, `space_stale`. Shots still reached both active
  ships after actual game-side destruction of a guest mirror and a host puppet.
  Neither game passed the freed attacker to TakeDamage or reported a fault.

## History
- 2026-12-19: opened.
- 2026-12-19: reproduced with a stale registration and verified the fix on two games.
- 2026-12-19: released in 0.8.9.
