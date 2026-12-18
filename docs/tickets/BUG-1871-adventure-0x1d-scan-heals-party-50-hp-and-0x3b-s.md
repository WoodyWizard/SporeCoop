---
id: BUG-1871
title: Adventure: 0x1D Scan heals party +50 HP and 0x3B Stone Axes stuns, shared lives off-by-one fails on last life, guest-led followers invisible/invincible, host party-difficulty lethal hits bypass downed, and Test Play drops deferred blobs
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, adv_editor, party_difficulty
signature:
docs:
related:
---

## Report
In Galactic Adventures, Scan (0x1D) healed teammates +50 HP and Stone Axes (0x3B) triggered fear stun; using the last shared life ('shared lives left: 1') immediately failed the adventure instead of respawning; in guest-led adventures followers (including host) were ignored and invincible to NPCs; host lethal hits under party_difficulty > 100% bypassed downed/rescue; Test Play discarded deferred remote terrain/resource blobs.

## Root cause
(1) adventure.cpp:1842-1957 misidentified 0x1D (Scan) as Ally Heal and 0x3B (Tribe Stone Axes) as Fear; (2) adventure_logic.h:387-395,466-473 returned OutOfLives/false/should_fail on lives_remaining 1->0 instead of >0 before decrement; (3) npc.cpp:1728,5689 gated ai_target and NPC->puppet damage forwarding on is_host(); (4) npc.cpp:5657 ran adventure::damage_filter on unscaled damage before party::npc_hits_player at 5788; (5) adv_editor.cpp:1470 did not flush g_deferred_blobs before o_SwitchToPlayMode.

## Fix
Removed misidentified 0x1D (Scan) heal and 0x3B (Stone Axes) fear entries in mods/coop/adventure.cpp while adding 0x4B (Freeze) and 0x55 (StunningDance); fixed shared lives off-by-one in mods/coop/adventure_logic.h so lives 4->3->2->1->0 all respawn before failing; enabled guest-led Adventure ai_target and NPC->puppet damage forwarding and pre-scaled party_difficulty lethal checks in mods/coop/npc.cpp; and flushed g_deferred_blobs before EnterTestPlay in mods/coop/adv_editor.cpp.

## Verification
- no-fail-run: verified directly against PatchData.package ability IDs and mods/coop/adventure*.{h,cpp}, npc.cpp, adv_editor.cpp on v0.8.8.5 (9901af49).
- PASS make test (incl. adventure_tests, binary_truth_check.py) and PASS adv_editor, party_difficulty in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
