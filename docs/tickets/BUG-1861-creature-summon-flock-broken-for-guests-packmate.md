---
id: BUG-1861
title: Creature: Summon Flock broken for guests, packmates never echo social abilities or retire on far AI pause, and corpses sink under terrain
status: fixed
kind: desync
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9, 591c4659
tests: make test, guest_pack_recruit
signature:
docs:
related:
---

## Report
Guest Summon Flock (0x33) birds flew to host or vanished in Rivals; guest packmates never echoed Sing/Dance/Charm/Pose during socializing and lost HUD cards when far from host; edible creature corpses sank underground on guests.

## Root cause
(1) drama.cpp:455-505 never registered transient flock members separately from permanent pack slots; (2) SocialResponse (0xD9C129) checks avatar->GetAnimalTarget() == target (null on guest puppet) and host_act never echoed 0x10000000 to guest packmates; (3) npc.cpp:3557-3562 retired guest packmates after 2s when host suspended far AI; (4) npc.cpp:4355-4364 skipped out_of_ground/mound snap for dead proxies.

## Fix
Tracked transient Summon Flock (0x33) spawns separately from permanent pack slots in mods/coop/drama.cpp and mods/coop/npc.cpp; echoed guest social abilities to guest packmates via orientation + PlayAbility in mods/coop/social.cpp without setting combat mpTarget; stopped retiring guest packmates after 2 s when far host AI suspends in mods/coop/npc.cpp; and applied out_of_ground / mound terrain snap to dead edible creature proxies on guests.

## Verification
- no-fail-run: verified directly against SporeApp.exe SocialResponse (0xD9C129) and mods/coop/npc.cpp on v0.8.8.5 (9901af49).
- FAIL (regression catch) guest_pack_recruit in out/lab/20261217-214350 (caught packmate combat aggro from setting puppet mpTarget).
- PASS make test (incl. npc_tests) and PASS guest_pack_recruit in out/lab/20261217-215543.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9, 591c4659 and verified for 0.8.8.6.
