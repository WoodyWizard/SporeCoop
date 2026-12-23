---
id: BUG-2062
title: adventure: Scenario_ShowTalkBubble NULL crashes (BUG-2049), 0-life immortal follower loop, premature leader fail, and Present deferral
status: fixed
kind: crash
stage: Adventure
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 416a010f 8c8d3045
tests: make test
signature:
docs:
related:
---

## Report
Scenario_ShowTalkBubble (0x00F0A5A0) dereferences [0x016C7D88] without null check and crashes at NULL+0x74 if cScenarioClass* is null; at lives_remaining==0 GuestRespawnState::on_lethal_hit returned false leaving followers immortal at 1 HP spamming LIFE_DOWNED while leader failed immediately without setting has_fail_reason; K_TIME_SYNC called o_SetSpeed inside Present().

## Root cause
Disassembly of 0x00F0A520 and 0x00F0A5A0 confirmed [0x016C7D88] bubble manager lifetime and pre-check requirements; code audit confirmed lives_remaining==0 loop in adventure.cpp/adventure_logic.h.

## Fix
Added SporeCoop::Scenario_BubbleMgrPtr and SporeCoop::Scenario_CanShowTalkBubble guards before o_ShowTalkBubble; added eliminated state and allow_zero_lives handling so 0-life followers down cleanly without spamming, leader waits for all teammates before mission fail and sets job.has_fail_reason=true; deferred K_TIME_SYNC and resume calls out of Present().

## Verification
PASS: make test (adventure_tests including 0-life GuestRespawnState regression test, ASan/UBSan).
no-fail-run: disassembly crash fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
