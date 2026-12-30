---
id: BUG-2230
title: An earlier world state row can replace a newer guest target after delivery reordering
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1748, BUG-2213
---

## Report
A guest can apply an older host value after already receiving a newer value for the same world state row. With
host values 10 then 20, delivery in reverse order changes the next guest target to 10. A later refresh restores
20 in this example.

## Root cause
mods/coop/wsync.cpp:2095-2148 writes the mode and row payloads without a host revision.
net/connection.cpp:421-435 accepts a distinct late packet within its receive window. wsync.cpp:2220-2264
replaces the target and records local arrival time. The check at 2154-2185 validates mode and age but cannot
distinguish which target the host produced last.

## Fix
Open. Order updates per world and row, with an explicit reset on rebind and a wire version change if needed.
Separate packets for disjoint rows must still be accepted. Specify ordering for merged rows independently of
full replacements.

## Verification
An offline fixture compiled the production host_tick, on_message, guest_sync_task and net::Connection with one
replaceable row and a simulated game. Both packets reached the handler. In-order and reversed delivery applied
20 and 10 respectively, then both applied 20 at refresh. No game or live network test.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
