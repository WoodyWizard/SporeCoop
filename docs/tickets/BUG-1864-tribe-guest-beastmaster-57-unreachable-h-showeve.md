---
id: BUG-1864
title: Tribe: guest Beastmaster (57) unreachable, h_ShowEvent duplicates/leaks alerts, Shared Chieftain blocks abilities/guest survivors, and Outfitter epic runs in Present
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, tribe_epic, tribe_owners_reload, rivals_tribe, rivals_tribe_abilities_pets
signature:
docs:
related:
---

## Report
Guest Adaptable Beastmaster (type 57) silently failed in Tribe Together; h_ShowEvent duplicated relationship alerts on guest and leaked rival alerts to host; Shared Chieftain broke when sole survivor was guest-owned and blocked HUD weapons/instruments/consequence abilities; Outfitter epic restore ran inside Present() with a 2s save timeout.

## Root cause
(1) Unarmed non-leader GetAbilityCount (0xC24DB0) returns species_count+6, cutting off index species_count+6 (Beastmaster); (2) tribe.cpp:2948-3075 relayed locally-fired 0x507C1213..17, called o_ShowEvent before Rivals filter, whitelisted Timeline IDs 0xAF9432AB/0x7C5B1068, and mutated [hud+0x1C]; (3) can_share_chieftain hardcoded target_owner==0 and HUD helpers required owner==my; (4) epic_stash_tick called restore_stashed_epic directly inside SK_EV_FRAME with 2s timeout.

## Fix
Enabled Guest Beastmaster (57) in mods/coop/tribe.cpp by temporarily granting staff slot 0xB during non-leader invocation; hardened h_ShowEvent with local alert de-duplication, Rivals host filtering before o_ShowEvent, removal of dead Timeline IDs, and [hud+0x1C] restoration; generalized Shared Chieftain to any living survivor and allowed HUD weapons/instruments/consequence abilities in mods/coop/tribe_logic.h and mods/coop/tribe.cpp; and deferred Outfitter Epic restore out of Present() via run_outside_frame with a 10 s timeout.

## Verification
- no-fail-run: verified directly in mods/coop/tribe.cpp and SporeApp.exe GetAbilityCount (0xC24DB0) on v0.8.8.5 (9901af49).
- PASS make test (incl. tribe_tests) and PASS tribe_epic, tribe_owners_reload, rivals_tribe, rivals_tribe_abilities_pets in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
