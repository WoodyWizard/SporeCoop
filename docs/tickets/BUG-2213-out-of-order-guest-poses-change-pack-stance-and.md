---
id: BUG-2213
title: Out-of-order guest poses change pack stance and reset Space emigration before rejection
status: open
kind: desync
stage: Creature, Space
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0053, BUG-1770, BUG-2151
---

## Report
With the same guest continuously connected, deliver a movement snapshot
followed by an older one. The host can switch the guest's pack into sprint
until a later correction, even though the accepted state says standing.
In Space Rivals, a delayed menu pose can mark a completed emigration as
pending and trigger an unnecessary assignment resend.

## Root cause
mods/coop/net/session.cpp:712-719,1082-1089 records the latest timestamp but
still invokes the state callback for a reordered snapshot. In session_glue.cpp:
2115-2143 the host calls the menu and NPC handlers before SnapshotBuffer::push
rejects older states (net/interp.h:375-396). In contrast, HP and Civ use the
acceptance check after insertion. See npc.cpp:1814-1828 for stance changes
and space_rivals.cpp:279-285,1314-1316 for resetting and resending assignments.
This does not require slot replacement or a new connection.

## Fix
Open. Apply these changes only when the snapshot buffer accepts the incoming
state. Use the same accepted-state decision for all consumers. Test reordered
and duplicate packets, normal transitions and sender clock wrap.

## Verification
Compiled the production state callback, SnapshotBuffer, npc::on_player_state
and Space menu handler with mock session, role, clock and game adapters.
A standing pose at 200 ms followed by sprint at 150 ms retained pose 200
and one HP refresh but set pack sprint. A fresh standing pose at 250 cleared
it. A separate Space pose at 300 followed by menu at 250 retained pose 300
but cleared the applied flag. The fixture checks stance requests and the
assignment flag, without running gameplay or a network.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
