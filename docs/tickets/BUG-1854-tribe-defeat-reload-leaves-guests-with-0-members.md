---
id: BUG-1854
title: Tribe: defeat reload leaves guests with 0 members and autosave triggers mid-crisis without notifying guests
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 03:03:52, 03:10:31-03:11:35)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3, 5a1c217e
tests: tests/tribe_tests.cpp, tribe_owners_reload, tribe_gameover
signature:
docs:
related:
---

## Report
Autosave overwrote the save in the middle of a losing raid with 1 Chieftain and <10 food without notifying guests; reloading after defeat left both guests with 0 controllable tribe members ('I do not exist') even after new babies were born.

## Root cause
(1) autosave.cpp:46-113 never checked Tribal crisis state (active raid/combat, low hut HP, low living count with <10 food, or defeat) and never called g_feed/notified guests on save; (2) tribe_logic.h:72 computed share = total / players.size() == 0 when total < players, tribe_host.cpp:201 fixed the Chieftain to host, g_host.dealt did not advance on claim so new_owner gave the next baby to host again, member_balance did not re-check on births/deaths, and h_SetSelected (tribe.cpp:1418) hard-blocked guests with 0 living members from sharing control of the Chieftain.

## Fix
Added tribe::autosave_crisis_reason() deferring autosave by 45 s during Tribal raids/combat/low hut HP/low members with <10 food/defeat and broadcasting localized save notices to guests; changed tribe_logic::new_owner to lowest-living-count assignment; added birth/death zero-member rebalance in tribe_host.cpp; enabled Shared Chieftain fallback when own_living == 0 and total_living < players.size() with localized notice.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 03:03:52, 03:10:31-03:11:35).
- PASS make test (tests/tribe_tests.cpp) and PASS tribe_owners_reload, tribe_gameover in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3, 5a1c217e and verified for 0.8.8.5.
