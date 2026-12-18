---
id: BUG-1861
title: Creature: Summon Flock broken for guests, packmates never echo social abilities or retire on far AI pause, and corpses sink under terrain
status: open
kind: desync
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Guest Summon Flock (0x33) birds flew to host or vanished in Rivals; guest packmates never echoed Sing/Dance/Charm/Pose during socializing and lost HUD cards when far from host; edible creature corpses sank underground on guests.

## Root cause
(1) drama.cpp:455-505 never registered transient flock members separately from permanent pack slots; (2) SocialResponse (0xD9C129) checks avatar->GetAnimalTarget() == target (null on guest puppet) and host_act never echoed 0x10000000 to guest packmates; (3) npc.cpp:3557-3562 retired guest packmates after 2s when host suspended far AI; (4) npc.cpp:4355-4364 skipped out_of_ground/mound snap for dead proxies.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
