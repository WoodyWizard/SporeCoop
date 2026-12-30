---
id: BUG-2178
title: An elected guest Run Leader cannot send scenario NPC effects, sneak or sprint changes
status: open
kind: desync
stage: Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1670, BUG-1740
---

## Report
Have guests 1 and 2 enter a shared Galactic Adventure while host 0 remains outside.
Guest 1 wins the election. Its scenario NPC starts a keyed effect, sneaks or sprints.
No mirror update for any of the three events leaves the elected leader, so follower 2
can miss the effect or the stealth and sprint transition. This concerns NPC mirror
events only, independent of the separate ability event protocol.

## Root cause
mods/coop/mirror_fx.cpp:9-10,61-69 uses Run Leader ownership for scenario actors.
The three actual sender callbacks at 285-311 and 331-365 also require the session host.
When guest 1 leads, nobody satisfies both conditions. The receiver at 369 only accepts
slot 0 on clients and net/messages.def:188 declares a host-only route. The checks in
tests/npc_tests.cpp:70-80 exercise can_send and can_apply in isolation. They miss
the extra gates above. See mods/coop/adventure.cpp:669-688,6275-6307 for the election
and actor lookup.

## Fix
Open. Route scenario mirror events through the mission-scoped Run Leader relay,
including followers on the host. Preserve the existing host-only Creature and Tribe
paths. Check membership, avoid self-echo, and test leader changes with active effects.

## Verification
Compiled the actual PeerElection, RunVisitors, role predicates and three outbound
callbacks in an isolated C++ probe. Used a valid mirrored actor, successful key/token
lookups, changing sneak and sprint bytes, and counted calls at the send boundary.
With 0, 1 and 2 in the mission, leader 0 produced one send of each kind. With 1 and 2
only, leader 1 produced zero of each. No game or transport ran. Validate the follower's
actual NPC effect and motion state in a three-instance regression.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
