---
id: BUG-2223
title: Same-pass slot reuse can preserve a departed Creature cocoon while a new puppet is pending
status: open
kind: bug
stage: Creature
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: cocoon_lifecycle.py (isolated source probe)
signature:
docs:
related: BUG-1714, BUG-2095, BUG-2220
---

## Report
If a cocooned Creature puppet is awaiting a silent replacement when its owner departs, the cocoon can survive
an immediate reuse of the same slot. The replacement's new puppet can be passed to wrap for the old occupant's
cocoon.

## Root cause
mods/coop/puppets.cpp:281-286 and 1145-1152 preserve cocoon state during a visual rebuild. On player leave,
session_glue.cpp:2092,2111 first posts the leave and then despawns. puppets.cpp:244 forwards r.relook to
cocoon::puppet_gone at cocoon.cpp:465-479, preserving the entry. The final removal is a deferred leave
observer at cocoon.cpp:303-313,328. A join for the same slot purges that observer before the pump at
lifecycle.h:289-295. An active entry can reach puppets.cpp:1075-1076 and cocoon.cpp:391-407, where a different
body enters wrap.

## Fix
Open. Distinguish a terminal player departure from a same-occupant visual rebuild. Detach a terminal slot
synchronously and retain any native release work under the old occupant only. Do not let a replacement consume
that entry. Preserve cocoon continuity during a genuine same-player body change.

## Verification
A source probe ran real puppet_gone, the registered leave observer and the opening block of back with a
counting wrap substitute. A preserved entry followed by Leave(1), Join(1), pump remained active and requested
one wrap for a new body. Pumping before the join or using relook=false cleared it and requested zero wraps. No
live rendering was tested. A later invisible frame may independently clear the entry.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
