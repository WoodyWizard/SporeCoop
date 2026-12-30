---
id: BUG-2246
title: game::test_hang_apply immediately evicts Tribe citizens by checking only kCreatureNoun
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-30
source: Full nightly live lab sweep (20261230-050716 tribe_member_hang, tribe_air_release)
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 04279ace
tests: tribe_member_hang, tribe_air_release
switch: none (debug test_hang liveness check for Tribe citizens)
signature: "0 of 0 reads within 3 m"
docs:
related: BUG-1082, BUG-1493, BUG-2006
---

## Report
Holding Tribe members above the ground with `coop.tribe hang` (`game::test_hang`) failed immediately on the first physics tick (`air sent=0`, `tribe_member_hang` FAIL, `tribe_air_release` INCONCLUSIVE).

## Root cause
`game::test_hang_apply()` in `mods/coop/game.cpp:2672` checked `creature_listed(h.c)`, which only tests `listed(c, 0x18EB45Eu)` (`kCreatureNoun`). Tribe members have noun `0x18EB4B7u` (`kCitizenNoun`), so every Tribe citizen entry was evicted on the first tick.

## Fix
Updated `game::test_hang_apply()` in `mods/coop/game.cpp` to check `creature_listed(h.c) || listed(h.c, 0x18EB4B7u)` alongside `object_alive(h.c)` and serial verification.

## Verification
- Pre-fix live FAIL / INC: `out/lab/20261230-050716/tribe_member_hang.log` (`0 of 0 reads within 3 m`), `out/lab/20261230-050716/tribe_air_release.log` (`INCONCLUSIVE`).
- Post-fix live Wine PASS: `out/lab/20261230-151838` (`tribe_member_hang` OK 125 s, `tribe_air_release` OK 101 s; 0 faults).

## History
- 2026-12-30: Discovered during full 1,270-test nightly sweep (`tribe_member_hang`, `tribe_air_release`).
- 2026-12-30: Fixed in `04279ace` and verified live in `out/lab/20261230-151838`.
- 2026-12-30: released in 0.8.16.
