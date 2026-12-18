---
id: BUG-1859
title: Creature: guest SocialMeter bar missing or greyed out due to 0x941BD4BF status-5 deadlock, silent host_engage drops, hidden meter, and kWinHold/stale cleanup
status: open
kind: bug
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49) and user report on missing top social bar
role: guest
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
Guests frequently played Sing/Dance/Charm/Pose with audio and particles while no SocialMeter progress bar appeared at the top, all 4 social HUD buttons stayed greyed out, re-clicking the same creature silently failed, or the meter remained stuck over dead corpses / after walking away / on immediate recruit.

## Root cause
Six verified causes in mods/coop/social.cpp and SporeApp.exe: (1) h_Post sets g_engaged while meter_tick skips opening SocialMeter when sm==0/impressed/host-family/species-lag, 5 silent return paths in host_engage omit K_RESULT(false), and act_index plays abilities for 60s with no bar; (2) SocialPropose_End never runs on guest proxies and social.cpp never calls avatar->SetTarget(nullptr,0,0), leaving avatar BT in 0x941BD4BF so Creature_SocialAbilityStatus (0x00D1E720) returns status 5 (greying out all 4 buttons and blocking re-clicks); (3) meter_tick/K_PROMPT/K_PROGRESS never check meter_visible(m)==1; (4) kWinHold 1.5s skips SocialMeter_Reset on immediate re-engage; (5) guest_tick omits dead/revive::down/combat-stance/distance/deselect checks; (6) h_BarUse treats re-clicking target as Sing during non-Sing prompts, and rounds_needed ignores baby IsAdult.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
