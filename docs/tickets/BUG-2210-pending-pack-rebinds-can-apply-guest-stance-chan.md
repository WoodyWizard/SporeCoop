---
id: BUG-2210
title: Pending pack rebinds can apply guest stance changes to a recycled creature
status: open
kind: desync
stage: Creature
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
related: BUG-1560, BUG-1657, BUG-1770, BUG-1827
---

## Report
During an editor-related species change a guest pack member can be waiting
for a replacement network id. If another living creature occupies the saved
address before reconciliation, a guest sneak or sprint change can be applied
to the unrelated creature.

## Root cause
mods/coop/npc.cpp:3380-3400 stores the serial with the pending rebind.
The stance loop at 1782-1812 only checks the pending owner, address listing
and death flag. The adjacent flock loop and guest_pack_creatures at 1718-1721
also compare serials. The pack command loop at 1914-1917 repeats the omission.
posse_reconcile at 2293-2316,5714 eventually prunes stale records, but
coop_state.h:33-42 receives player states before world ticks, and
session_glue.cpp:2127 calls on_player_state at receive time.

## Fix
Open. Resolve pending pack entries by the original live serial and owner
immediately before using them. Share this check across stance, pack commands
and owner queries. Preserve normal rebinds with unchanged serials.

## Verification
Compiled on_player_state and set_guest_pack_stance with the real rebind
and flock containers, a fixed listed address and a counting sneak setter.
With saved serial 11 and current serial 11, both paths made one call.
Changing only the current serial to 12 yielded zero calls for a flock member
but still one for a pending rebind. The test models the reuse window before
the reconciliation tick. Live reuse frequency and command effects were not
measured.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
