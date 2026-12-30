---
id: BUG-2209
title: Host can acknowledge a food contribution then discard it during an editor visit
status: open
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local module review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0691, BUG-2069, BUG-2208
---

## Report
A host with no food bundles accepts a guest contribution of 20. If the deferred bundle creation runs while an
editor is open, the host can later acknowledge the guest sequence with a zero total and no remaining debt. This
can remove the guest's change from the ledger even though no food was added.

## Root cause
mods/coop/shared.cpp:756-783 records the sequence and calls add_counted. At 360-365 a deferred operation counts
as applied. The callback at 130-140 clears g_food_pending_active before checking the game mode. In an editor it
returns without storing the amount as owed. The guard at 542-543 now permits a later Tribe tick to send the
acknowledgement and unchanged physical total at 569-597. The world and stage epoch need not change.

## Fix
Open. Preserve a same-world contribution until it is applied or transferred to the existing owed accounting.
Keep a separate cancellation path for a true world change. Only publish the acknowledgement with a consistent
total, including when another contribution arrives.

## Verification
Used production on_message, tick, food logic and wire codecs with a queued callback and simulated empty
container. Host received +20 with sequence 1. Running the callback in Tribe gave total 20, ack 1. Changing only
the mode during the callback to Editor, then returning to the very same Tribe epoch, produced total 0, ack 1,
owed 0 even at a later broadcast. This models event ordering. The live frequency of this timing has not been
measured.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
