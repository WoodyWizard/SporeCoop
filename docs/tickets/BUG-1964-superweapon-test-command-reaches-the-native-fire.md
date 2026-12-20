---
id: BUG-1964
title: Superweapon test command reaches the native fire path while leaving Civilization
status: fixed
kind: crash
stage: Civ
reported: 2026-12-19
source: Fault in civ_sw_replace lab 20261219-135717 during a rejoin
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5a05d3b3
tests: civ_sw_guest_replace, civ_sw_replace
switch: none (a toggle would deliberately expose a native fault in a diagnostic command)
signature: 0x00FEB920 MissionManager_IsMission201Finished
docs:
related: BUG-0966, BUG-1780, BUG-1963
---

## Report
The guest console sent a second Civilization superweapon command while a rejoin was loading a replacement save. The game caught an access violation and interrupted the command and frame. The process continued. This was a diagnostic command, with no evidence of a normal HUD click reaching the same path.

## Root cause
The test issued its next command while the guest was already in the galaxy menu. The previous civilization was still addressable and the debug entry point tried to fire through the native path outside the active stage. Type 9 is a valid targeted weapon.

## Fix
Reject the command before looking up the civilization or iterating city objects if the stage is unavailable or exiting. Validate the type and target before invoking the game's weapon handler. Exercise the menu case independently of the two-vote pause test.

## Verification
- FAIL in out/lab/20261219-135717. The guest log recorded Galaxy menu at 13:57:41.002 and a caught fault in the coop.civ command at 13:57:41.500. The test recorded one guest fault at 0x00FEB920.
- PASS in out/lab/20261219-140048. The menu returned "not in civ stage" for type 9 and the host had no active vote. The in-stage control sent a valid type 9 request to the host. Both scenarios reported zero faults.

## History
- 2026-12-19: reproduced, fixed and verified.
- 2026-12-19: released in 0.8.9.
