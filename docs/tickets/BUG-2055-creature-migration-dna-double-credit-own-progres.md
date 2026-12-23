---
id: BUG-2055
title: creature: migration DNA double-credit, own_progress debt race/leak, revive/social SEH, Lv5 spoof, and Creature Rivals host Influence
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: eb6ab957
tests: make test
signature:
docs:
related:
---

## Report
nest.cpp immediately credited dna_add_raw on own_progress migration before async cGoal::GrantDna fired and trusted guest dna_awarded <= 500 without proximity checks; own_progress kDebtSet wiped fresh revive debt and leaked g_debt across kWorldChange; revive forgot g_kill_body on mode exit and PvpDamageScope lacked CALL_GUARD; social.cpp K_GOAL trusted dna < 10000 without peer_elsewhere, h_GoalUpdate stored g_goal without SEH swap, and host_act let guests override verified puppet ability levels; creature_hp h_Scale lacked SEH swap; creature_rivals lost host +10 Influence from stale 1 Hz by_player[0] and truncated GD-41 checks at 12 UI entries.

## Root cause
Code inspection confirmed async 10-25 s cGoal::GrantDna timing in nest.cpp, unconstrained kDebtSet overwrite and missing WORLD_STATE clears in own_progress.cpp, missing g_kill_body check in revive.cpp, unconditional guest_key/guest_pts override in social.cpp:2849, and stale table reads in creature_rivals.cpp.

## Fix
Replaced immediate guest migration DNA with delayed PendingGuestMigDna fallback routed through pay_debt() + capped DNA/proximity validation; added monotonic DebtGuard with wire-compatible optional gen + WORLD_STATE clears + mode-gated pay_debt(); added g_kill_body reset + CALL_GUARD_DEPTH in revive; hardened social K_GOAL, h_GoalUpdate swap, and fallback-only guest_pts; wrapped creature_hp h_Scale in game::swap_open; refreshed live host table and enforced full-planet GD-41/Protect validation in creature_rivals.cpp.

## Verification
PASS: make test (own_progress_tests, revive_tests, social_tests, creature_rivals_tests, ASan/UBSan).
no-fail-run: multi-bug audit fix verified via host test suite.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
