---
id: BUG-1846
title: Creature: mating call heart/ring VFX loops indefinitely on partner puppets and host mates
status: fixed
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:09:02, 01:16:12)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: make test, creature_mating
signature:
docs:
related:
---

## Report
Mating call heart/ring particles (0xE1B24DDB / 0x4EC6CD85) remained stuck on partner puppets and nest mates indefinitely after mating finished.

## Root cause
SporeApp.exe stops bone-attached mating VFX (0xE1B24DDB, 0x4EC6CD85) via cCreatureBase::StopAttachedEffect (0x00C152B0), which SporeCoop never hooked. game.cpp:1235-1259 discarded the extra key and create_creature_effect (game.cpp:1354) passed extra = 0 so the effect could not be stopped by key; effects.cpp and mirror_fx.cpp treated pool == 3 as unkeyed one-shots with no stop relay or TTL; nest.cpp:996 started 0x4EC6CD85 on pool 2 instead of keyed pool 3 (0x00C150D0).

## Fix
Hooked SporeCoop::cCreatureBase_StopAttachedEffect (0x00C152B0) in game.cpp, preserved extra stop keys in h_CreateCreatureFx/create_creature_effect, relayed keyed pool == 3 stops with 8 s safety TTL in effects.cpp and mirror_fx.cpp, and switched nest.cpp mating reply 0x4EC6CD85 to keyed pool-3 attached VFX with 10 s fallback stop timer.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4) and binary-verified in BT_MatingCallExit (0x00D8FB2E).
- PASS make test and PASS creature_mating in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
