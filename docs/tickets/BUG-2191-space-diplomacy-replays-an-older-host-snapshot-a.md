---
id: BUG-2191
title: Space diplomacy replays an older host snapshot after newer war and peace updates in the same receive pass
status: open
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: diplomacy_order.py (local source harness)
signature:
docs:
related: BUG-0544, BUG-1733
---

## Report
In Space Together, the host sends a periodic table for an already contacted, neutral NPC, then
declares war on it. When the guest receives both messages before the next outside-frame callback,
it declares war and immediately makes peace. Starting from war and sending a newer peace update
instead puts the guest back at war. The next authoritative table may repair the flags, but the
guest has already made two opposing diplomatic calls.

## Root cause
* `mods/coop/space_diplomacy.cpp:1558-1619` queues `K_STATE` in `g_in` and accumulates `K_SNAP`
  in a separate `g_snap_in` table. Completing a table sets a flag. Lines 1477-1483 schedule
  just one callback. Multiple valid messages can arrive before it runs
  (`mods/coop/net/session.cpp:1574-1582`, `sporekit/console.cpp:63-71`).
* `inbox_task` (1424-1448) applies all ordinary changes before the complete table regardless of
  receipt order. `reconcile` (1309-1332) calls the opposite state function when the older flags
  differ. The recent-local-action guard does not apply to a guest observing two host messages.
  Periodic snapshots are sent at lines 1931-1933.

## Fix
Open. Record each complete snapshot in the same ordered replay stream as the changes, with its
own records, reply target and world epoch. Keep partially assembled chunks separate. Preserve
the existing caps and the recent-local-action guard. Always applying snapshots first would
break the opposite order, including a host correction sent after a state change.

## Verification
Local `out/review-main-c4c41e0d/modules/space/diplomacy_order.py` and `diplomacy_order.log`.
The C++ harness uses the production wire formats, receiver, inbox replay, state setter, snapshot
application and reconciliation. The engine is represented by one met NPC, no event modifiers and
logged war/peace callbacks. Each run asserts one decoded snapshot and one applied change.
* Draining after each message preserved the later change in both directions.
* Delivering state then snapshot in a batch correctly let the snapshot win.
* Delivering snapshot then state in a batch also let the snapshot win. The calls were war then
  peace for the neutral baseline and peace then war for the wartime baseline.

No game run. Test both orders with an NPC, plus a multi-chunk snapshot followed by a state delta.

## History
- 2026-12-29: Opened after reproducing both reversed transitions against main c4c41e0d.
