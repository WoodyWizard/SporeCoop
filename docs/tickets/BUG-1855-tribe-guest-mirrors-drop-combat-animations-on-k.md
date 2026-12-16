---
id: BUG-1855
title: Tribe: guest mirrors drop combat animations on K_HOLD_ITEM/PlayAnimTo and lack spear projectile and raid event relays
status: open
kind: desync
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:29:42, 00:36:08, 00:45:12, 00:45:40, 03:07:11)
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
Guest players saw tribe members stand frozen instead of playing melee/spear attack animations or throwing spears, and received zero notifications when an enemy tribe raided or stole food.

## Root cause
(1) game.cpp:657-679 lacked a re-entrancy guard around o_PlayAnimTo, firing duplicate K_START records when PlayAnimTo called PlayAnimation internally; (2) tribe_anims.cpp:419-437 sent K_HOLD_ITEM before K_START, tripping both 0.5 s hold_play_at/hold_at filters in tribe.cpp:3378-3398 and dropping combat K_START; (3) K_START used 120 ms unreliable ticks with 1.5-2.0 s K_NOW throttle and 0.35 s kHoldUnsent; (4) cArtilleryProjectile::LaunchProjectile (0x00CB71C0) and Simulator::cUIEventLog::ShowEvent (0x00DD85E0, group 0x182CD6CE raid/food-steal/under-attack/death events) were not hooked or relayed.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
