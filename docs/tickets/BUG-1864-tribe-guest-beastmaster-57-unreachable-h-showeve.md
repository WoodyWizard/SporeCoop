---
id: BUG-1864
title: Tribe: guest Beastmaster (57) unreachable, h_ShowEvent duplicates/leaks alerts, Shared Chieftain blocks abilities/guest survivors, and Outfitter epic runs in Present
status: open
kind: bug
stage: Tribe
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
Guest Adaptable Beastmaster (type 57) silently failed in Tribe Together; h_ShowEvent duplicated relationship alerts on guest and leaked rival alerts to host; Shared Chieftain broke when sole survivor was guest-owned and blocked HUD weapons/instruments/consequence abilities; Outfitter epic restore ran inside Present() with a 2s save timeout.

## Root cause
(1) Unarmed non-leader GetAbilityCount (0xC24DB0) returns species_count+6, cutting off index species_count+6 (Beastmaster); (2) tribe.cpp:2948-3075 relayed locally-fired 0x507C1213..17, called o_ShowEvent before Rivals filter, whitelisted Timeline IDs 0xAF9432AB/0x7C5B1068, and mutated [hud+0x1C]; (3) can_share_chieftain hardcoded target_owner==0 and HUD helpers required owner==my; (4) epic_stash_tick called restore_stashed_epic directly inside SK_EV_FRAME with 2s timeout.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
