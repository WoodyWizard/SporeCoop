---
id: BUG-2061
title: space: K_STAR_OWNER takeover, GD-47 host bypass, 1000x backpressure unit mismatch, squadron ABA, eco HUD BUG-2048, UTF-8/leaks, and legacy F9 Rivals
status: fixed
kind: bug
stage: Space
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 49cc73c0
tests: make test
signature:
docs:
related:
---

## Report
space_diplomacy.cpp accepted arbitrary guest K_STAR_OWNER transfers, bypassed GD-47 on host, allowed guest K_TRIBUTE kStart, and forgot spaceext::rivals() in star_transfer_pre; space_badges.cpp allowed unbounded K_BADGE_PROGRESS spam without peer_elsewhere; spacecoop_terra.cpp broke legacy F9 Rivals war sync and unclamped water level; space_rivalry.cpp K_REQ bypassed spacerivals::active(); squadron.cpp erased g_escort_mirror_of by raw pointer without serial check; space_map/space_eco/spacecoop compared Session::pending_to() message count against 256*1024 bytes; spacecoop.cpp eco-disaster HUD misidentified missions and ignored mbIsDiseased; space_allies.cpp corrupted non-ASCII names and leaked cCityData; space_planets.cpp missed space_other(); space_map.cpp charged Sporebucks on event beacon jumps.

## Root cause
Code and binary inspection confirmed pending_reliable() returns rel_out_.size(), cMissionEradicate=0x02F99994 (+0x1F0==0x389683F8) / cMissionBiosphere=0x0437444B / mbIsDiseased=+0xB62, and cCityData::~cCityData at 0x00FF1270.

## Fix
Hardened K_STAR_OWNER, host-side GD-47, K_TRIBUTE origin==0, and legacy F9 Rivals; added delta cap, rate limit, and peer_elsewhere to space_badges.cpp; fixed legacy F9 Rivals dispatch and water clamping in spacecoop_terra.cpp; blocked K_REQ during spacerivals; added serial-checked forget_escort_mirror and dying-mirror save protection in squadron.cpp; fixed pending_to thresholds from 256*1024 to 256 messages; fixed eco-disaster HUD via GetNounID/mSpeciesKey/mbIsDiseased; fixed UTF-16->UTF-8 str16() and cCityData freeing/clamping in space_allies.cpp; added space_other() in space_planets.cpp; made RAID/ECO/MISSION beacon jumps free.

## Verification
PASS: make test (space_tests, space_rivals_tests, ASan/UBSan).
no-fail-run: audit fix verified via disassembly and host test suite.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
