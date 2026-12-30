---
id: BUG-2181
title: A guest Cell card from a previous planet blocks reporting or picking it in a new campaign
status: open
kind: bug
stage: Cell, Creature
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
related: BUG-1565, BUG-1793, BUG-1875
---

## Report
A guest reports a Cell diet on planet A. Load another campaign B in the same session with no stored history for
that guest. Starting at Creature, the guest cannot select a starting Cell card even when the host allows it.
Starting at Cell with the same diet, the guest suppresses the first report for B and can inherit the host card
if the diet never changes.

## Root cause
mods/coop/history.cpp:132-170 resets g_cell_sent at session end only. stage_pick_locked at 814-828 tests this
value even after receiving a fresh K_RECORD without earned or picked bits at 1158-1170.
send_cell_card_if_changed at 1041-1052 suppresses a matching value. The host independently loads per-world
records at 236-266. This is separate from the host store isolation in BUG-1793.

## Fix
Open. Scope the last report to the host campaign identity. Invalidate stale diet state when the campaign changes
while keeping the final Cell report available through a normal Cell to Creature transition. Test both paths with
identical diets and an unchanged connection.

## Verification
A native fixture compiled the real history.cpp lifecycle registrations, send helper and pick guard with
history_logic.h, a stub mode and a counting transport. Sending Herbivore twice in A emitted one message. After a
world reset and a fresh empty own record, the host allowed a Cell pick in Creature and the guest denied it. In
Cell another Herbivore emitted zero messages, Carnivore emitted one. A session reset restored both selection and
reporting. No game or live world transfer was run.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
