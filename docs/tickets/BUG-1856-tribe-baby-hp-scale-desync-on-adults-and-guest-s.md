---
id: BUG-1856
title: Tribe: baby HP/scale desync on adults and guest spearmen cannot attack enemy babies wrapped in cHitSphere
status: open
kind: desync
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:32:36, 00:33:37, 00:37:01, 00:38:20, 00:50:00)
role: guest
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
Adult tribe members displayed 58 HP (baby max HP) or baby/adult size mismatches on guests, and guest spearmen could not attack enemy babies.

## Root cause
(1) tribe_mirrors.cpp:351-361 pick_bind ignored member age, local cCreatureCitizen::GrowUp (0x00C248C0) ran unblocked on guest mirrors, tribe_mirrors.cpp:763-766 wrote raw host HP across age/species mismatches, and fields::kScale (tribe.cpp:1699) overwrote grown adults with cached baby scale; (2) SporeApp.exe wraps Tribal babies in cHitSphere (0x02E72CAE, owner citizen at +0x24C), and encode_target (tribe.cpp:1433-1453) neither cast to cGameData (0x17F243B) nor unwrapped cHitSphere+0x24C, causing host resolve_target to reject attack orders on enemy babies.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
