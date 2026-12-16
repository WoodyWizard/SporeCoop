---
id: BUG-1857
title: Tribe: guest consequence abilities fail on stale cPlayer cache and non-chieftain cooldown vector bounds
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:29:29, 00:35:24, 00:54:50)
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: make test, rivals_tribe_abilities_pets
signature:
docs:
related:
---

## Report
Guests in Tribal stage either saw host's disabled consequence abilities or clicked their own enabled consequence abilities only for a 2 s fake cooldown to pass with nothing happening on host.

## Root cause
(1) CheckConsequenceAbilityUnlocked (0x00D1F400) caches unlocked ability bitmasks in cPlayer+0x698 under keys 0x5FF7BAF/0x5FF7BB6; history::guest_tick (history.cpp:757-764) wrote guest cards without invalidating those cache keys, and tribe_social_guest_tick (tribe.cpp:6171-6195) did not rebuild the bar when cards changed; (2) in Tribe Together, host_consequence_ability (tribe.cpp:5526-5565) checked ab_idx < cd_vec_count on a non-chieftain member whose cooldown vector (+0xC28) only has species_count entries while consequence indices sit at species_count + 1..6, rejecting every guest member with NoChieftain.

## Fix
Erased cached Tribal consequence bitmask keys 0x05FF7BAF and 0x05FF7BB6 via SporeCoop::Player_RemoveProperty (0x00C774C0) in history::guest_tick on card writes; tracked (cell_card, creature_card) in tribe_social_guest_tick to trigger queue_bar_rebuild(); grew non-chieftain cooldown vector (+0xC28) via cCreatureBase vt 0xAC/4 under ScopedTribePtr in host_consequence_ability and aligned h_BarStatus with host eligibility.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 00:29:29, 00:35:24, 00:54:50).
- PASS make test and PASS rivals_tribe_abilities_pets in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
