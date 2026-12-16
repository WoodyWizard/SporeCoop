---
id: BUG-1846
title: Creature: mating call heart/ring VFX loops indefinitely on partner puppets and host mates
status: open
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:09:02, 01:16:12)
role: both
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Mating call heart/ring particles (0xE1B24DDB / 0x4EC6CD85) remained stuck on partner puppets and nest mates indefinitely after mating finished.

## Root cause
SporeApp.exe stops bone-attached mating VFX (0xE1B24DDB, 0x4EC6CD85) via cCreatureBase::StopAttachedEffect (0x00C152B0), which SporeCoop never hooked. game.cpp:1235-1259 discarded the extra key and create_creature_effect (game.cpp:1354) passed extra = 0 so the effect could not be stopped by key; effects.cpp and mirror_fx.cpp treated pool == 3 as unkeyed one-shots with no stop relay or TTL; nest.cpp:996 started 0x4EC6CD85 on pool 2 instead of keyed pool 3 (0x00C150D0).

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
