---
id: BUG-1859
title: Creature: guest SocialMeter bar missing or greyed out due to 0x941BD4BF status-5 deadlock, silent host_engage drops, hidden meter, and kWinHold/stale cleanup
status: fixed
kind: bug
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49) and user report on missing top social bar
role: guest
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9, 591c4659
tests: make test, creature_social_bar, creature_social_meter, creature_social_prompts, creature_social_kinds, creature_social_kinds_keys, creature_social_midstate, social_leave_meter, social_meter_retry
signature:
docs:
related:
---

## Report
Guests frequently played Sing/Dance/Charm/Pose with audio and particles while no SocialMeter progress bar appeared at the top, all 4 social HUD buttons stayed greyed out, re-clicking the same creature silently failed, or the meter remained stuck over dead corpses / after walking away / on immediate recruit.

## Root cause
Six verified causes in mods/coop/social.cpp and SporeApp.exe: (1) h_Post sets g_engaged while meter_tick skips opening SocialMeter when sm==0/impressed/host-family/species-lag, 5 silent return paths in host_engage omit K_RESULT(false), and act_index plays abilities for 60s with no bar; (2) SocialPropose_End never runs on guest proxies and social.cpp never calls avatar->SetTarget(nullptr,0,0), leaving avatar BT in 0x941BD4BF so Creature_SocialAbilityStatus (0x00D1E720) returns status 5 (greying out all 4 buttons and blocking re-clicks); (3) meter_tick/K_PROMPT/K_PROGRESS never check meter_visible(m)==1; (4) kWinHold 1.5s skips SocialMeter_Reset on immediate re-engage; (5) guest_tick omits dead/revive::down/combat-stance/distance/deselect checks; (6) h_BarUse treats re-clicking target as Sing during non-Sing prompts, and rounds_needed ignores baby IsAdult.

## Fix
Resolved all six guest SocialMeter causes in mods/coop/social.cpp and mods/coop/social_logic.h: (1) emitted K_RESULT(false) on all five previously silent host_engage rejection paths, preserved prompt-confirmed g_engaged, and added guest prompt-confirmed sociability fallback; (2) hooked SporeCoop::Creature_SocialAbilityStatus (0x00D1E720) to override stale 0x941BD4BF status 5 when g_engaged >= 0 and cleared avatar mpTarget on session end/reset; (3) checked meter_visible(m) in meter_tick and on K_PROMPT/K_PROGRESS to force reopen hidden meters; (4) forced SocialMeter_Reset on immediate re-engage during kWinHold; (5) cancelled stale g_engaged and closed the meter on dead/KO/too-far/combat-stance/target-switch without false ground-click cancellation; (6) stopped h_BarUse from substituting Sing on target re-click during non-Sing prompts and factored baby IsAdult into rounds_needed.

## Verification
- no-fail-run: observed on user video report and verified statically against SporeApp.exe 0x00D1E720 (v0.8.8.5, 9901af49).
- FAIL (regression catch) creature_social_bar, creature_social_prompts in out/lab/20261217-214350 (caught false ground_cancel at 1.5 s).
- PASS make test, PASS creature_social_bar, creature_social_meter, creature_social_prompts, social_leave_meter in out/lab/20261217-215543, and PASS creature_social_kinds, creature_social_kinds_keys, creature_social_midstate, social_meter_retry in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9, 591c4659 and verified for 0.8.8.6.
