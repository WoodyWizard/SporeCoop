---
id: BUG-2208
title: Two food totals before guest bundle creation can report a purchase that never happened
status: open
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local module review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0572, BUG-2069, BUG-0106
---

## Report
A guest with an empty food container receives two valid Tribe Together totals of 20 and 25 in one receive pass.
With no local action, the guest ends up with 5 and sends MSG_RES_ADD for -20 to the host. A following total of
zero instead of 25 can leave a stale 20 visible until another reconciliation.

## Root cause
mods/coop/shared.cpp:158-167 defers creation of the first bundles. The guest records the future target as synced
at 747-753. A second MSG_RES reaches 724-725 with the physical container still empty. SharedLedger::fold treats
0 minus 20 as a purchase. An increasing total schedules only the remainder. A zero total does not supersede the
stale pending callback. The tick guard at 542-543 does not guard the receive path. Guest sending at 601-625
emits the artificial spend. mods/coop/net/session.cpp:1574-1582 can receive multiple messages per frame.
BUG-2069 addresses host contributions.

## Fix
Open. Reconcile successive totals against the effective pending food value and replace or cancel a superseded
target even at zero. Distinguish real local changes from unmaterialized food. Add controls for outstanding
purchases and split deliveries.

## Verification
Ran production on_message, tick, food_add_task, apply_food_impl, wire codecs and SharedLedger with an in-memory
bundle, recording transport and queued engine callbacks. Consecutive 20 then 25 produced food 5 and one -20
return. Inserting the callback between messages produced 25 and no return. A repeated 20 gave 20 in both cases.
For 20 then 0 the batched case kept 20 with no outbound delta, the split case had zero. No live game or network.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
