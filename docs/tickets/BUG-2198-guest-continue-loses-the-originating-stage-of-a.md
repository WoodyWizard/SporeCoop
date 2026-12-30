---
id: BUG-2198
title: Guest Continue loses the originating stage of a pending Rivals draft payout
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1552, BUG-1817, BUG-2056
---

## Report
When a guest retains a Rivals draft payout and later continues as host, the source stage can become
unrestricted. A claim for the wrong stage can consume a reward reserved for a later transition.

## Root cause
mods/coop/wire/rivals.h:230,313,399,539 only transports pending_payout amounts. A fresh guest keeps
pending_payout_stage at Stage::None. world.cpp:2483-2499 exports the guest snapshot for Continue.
rivals.cpp:2349-2350 exports the missing stage as 255, rivals_logic.h:2035-2042 accepts it, and
rivals.cpp:507-512 restores it. take_pending_payout_for at rivals_logic.h:1443-1455 permits any source for None.
For example tribe_rivals.cpp:4428 looks for Creature while civ_rivals.cpp:4821 looks for Tribe.

## Fix
Open. Preserve source stage per player through a compatible wire extension and handoff. Reset stale sources on
zero balance. Keep legacy handling explicit and test mismatched claims before the correct transition.

## Verification
A native fixture performed a Tribe draft pick and a complete Snapshot write/read/apply. Direct host export
preserved Tribe (2) and 100. Guest export decoded as None (255) and 100. With stable synthetic keys, restoring
that guest handoff via apply_persisted_for_present_players paid 100 on a Creature-source request and zero on
Tribe. Direct control paid zero then 100. The test covers the source guard and handoff payload, not actual
gameplay timing, slot files or currency grants.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
