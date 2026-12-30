---
id: BUG-2224
title: The stage compatibility table omits active world state and voting messages
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1137, BUG-1249, BUG-1546, BUG-1550
---

## Report
A declared major revision mismatch can pass the stage-specific join decision despite active messages from that
family. This is a compatibility policy gap for mismatched builds. The test changes one revision in memory, and
does not claim that two published builds already disagree.

## Root cause
mods/coop/net/messages.def:100-105,169,186,205 assigns WSTATE and RIVALS_FACTION to npc and VOTE to creature.
The npc stage mask omits Cell and Space. Creature omits Cell. wsync.cpp:1983-1999,2119 emits Cell spending and
Space design rows. space_rivals.cpp:1069-1071 uses faction updates. vote.cpp:1581-1588,1929-1943 starts the Cell
transition vote and emits VOTE. The reply READY is session-wide. net/compat.h:73-77,93-103 ignores mismatches
outside the mask in the join check at net/session.cpp:906,929-937. tests/validate_tests.cpp:1813-1819 even
expects the Creature conflict to be ignored in Cell.

## Fix
Open. Give cross-stage messages an explicit compatibility contract. Cover their actual consumers with the stage
mask or a separately versioned shared envelope. Keep unrelated families optional and retain minor-version
interoperability. Add tests based on real active rows and vote scenarios before changing join behavior.

## Verification
Compiled msg_info, my_families, conflict and the Cell and Space row predicates. Starting with identical tables
produced no conflict. Incrementing only npc rev was detected for WSTATE in Civ but missed in Cell and Space. The
Space faction case was also missed. Incrementing creature rev was detected for VOTE in Creature but missed in
Cell. READY in Cell and all-family checks caught their respective changes. This tested decisions without opening
a session.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
