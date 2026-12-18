---
id: BUG-1871
title: Adventure: 0x1D Scan heals party +50 HP and 0x3B Stone Axes stuns, shared lives off-by-one fails on last life, guest-led followers invisible/invincible, host party-difficulty lethal hits bypass downed, and Test Play drops deferred blobs
status: open
kind: bug
stage: Adventure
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
In Galactic Adventures, Scan (0x1D) healed teammates +50 HP and Stone Axes (0x3B) triggered fear stun; using the last shared life ('shared lives left: 1') immediately failed the adventure instead of respawning; in guest-led adventures followers (including host) were ignored and invincible to NPCs; host lethal hits under party_difficulty > 100% bypassed downed/rescue; Test Play discarded deferred remote terrain/resource blobs.

## Root cause
(1) adventure.cpp:1842-1957 misidentified 0x1D (Scan) as Ally Heal and 0x3B (Tribe Stone Axes) as Fear; (2) adventure_logic.h:387-395,466-473 returned OutOfLives/false/should_fail on lives_remaining 1->0 instead of >0 before decrement; (3) npc.cpp:1728,5689 gated ai_target and NPC->puppet damage forwarding on is_host(); (4) npc.cpp:5657 ran adventure::damage_filter on unscaled damage before party::npc_hits_player at 5788; (5) adv_editor.cpp:1470 did not flush g_deferred_blobs before o_SwitchToPlayMode.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
