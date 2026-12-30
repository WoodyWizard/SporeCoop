---
id: BUG-2186
title: Rivals carries Influence and pending draft rewards into an unrelated campaign
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1551, BUG-1817, BUG-2056
---

## Report
A player who has earned Influence and a pending Rivals winner payout can carry both into an unrelated fresh
campaign opened in the same session. The host can record these balances against the second world and the normal
matching stage can draw the old payout there.

## Root cause
mods/coop/rivals.cpp:727-759 detects a different world and resets its persisted snapshot, but calls
inf.reset_stage and draft.reset_active. Those preserve up to 50 Influence and all pending payouts respectively
(rivals_logic.h:837-847,1276-1297). A broadcast syncs the retained values under the new campaign at
rivals.cpp:269-272,286-290,574. The stored-world path at 765-792 also uses the partial resets and only fills a
pending payout slot if empty at 507-512.

## Fix
Open. On a confirmed campaign change, clear all world-owned Influence and draft state before restoring the
destination store. Preserve carryover and legitimate payouts between adjacent stages of one campaign. Cover an
empty destination and one with its own pending amount.

## Verification
A native fixture ran disk_load_if_opened, sync_persisted_from_state and the Rivals draft code with an in-memory
Store, mock roster and no network. A Creature draft pick produced 100 with 75 Influence on planet A. Opening an
empty B left 50 Influence and 100 pending both live and in B's in-memory persistence snapshot. The Tribe-source
claim returned zero and the Creature-source claim returned 100. A full reset cleared both. No game, actual save
or downstream currency grant was tested.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
