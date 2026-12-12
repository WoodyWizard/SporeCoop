---
id: BUG-1817
title: "Rivals Meta, Presets, Voting, Progression & Core design: All-rivals preset fixes, Civ Rivals planner clock pause, F9 swap lock, DC persistence, Diplomacy/Influence/Draft/Chronicle rebalance, Votes & Continue handoff"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-01..03, GD-06, GD-15, GD-17, GD-28, GD-35, GD-40..43, GD-51, GD-65..68)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, rivals_presets, rivals_core, rivals_editor_drama, rivals_midgame_history, host_pause_rivals
signature:
docs:
related:
---

## Report
Cross-stage Rivals meta, preset, voting, history, creation-swap, and host-handoff design flaws audited on v0.8.8.1:
- GD-01/02/65: All-rivals preset corrupted global Session settings (disabling Space allies/finale and enabling FF in mixed campaigns).
- GD-03: Civ Rivals planner pause did not budget pause time or freeze Rivals timers.
- GD-06: Live F9 creation swaps had no live-swap lock or spawn grace.
- GD-07/09/28/51: Downed players could open editors; MSG_DNA_ADD lacked pacing/clamping; positive Guest editor refunds were lost.
- GD-15/66: Votes lacked initiator tracking, 'Not yet' veto, ready-reset on next-stage mode toggle, and 120 s load/editor kick grace.
- GD-17/35/41/42/43: Rivals diplomacy/Influence/protections/ranks/payouts dropped on disconnect, lacked 60 s truce, 30 s decline CD, Cancel break / War now, 50 Inf carryover cap, 60 s NPC action CD, hostile-only SmoothOver, Draft payout caps, and fair Chronicle tie-break.
- GD-40: Mid-game history picks could be repeated to stack multiple Space archetype tools.
- GD-67/68: Continue host handoff dropped Rivals/Own-Progress meta state; Tribe/Civ away-play notices were unclear.

## Root cause
Verified across mods/coop/rivals*.{h,cpp}, mods/coop/settings_core.h, mods/coop/vote.cpp, mods/coop/history.cpp, mods/coop/creations.cpp, mods/coop/world.cpp, and mods/coop/host_busy.cpp. Follow-up live lab run (20261211-193500) also caught a GD-40 edge case in mods/coop/history.cpp where initial Host-seeded Space cards consumed g_space_archetype_applied_once before the guest's one-time mid-game philosophy pick, and SESSION_STATE did not reset g_space_since across rejoin.

## Fix
Implemented all cross-stage Rivals meta, voting, history, and core fixes in e2c10d53 and resolved the GD-40 history.cpp pick/rejoin edge case in cc1b730f:
- GD-01/02/65: Preserved Space allies/finale and Together settings under dynamic per-stage gating; kept kFriendlyFire=0; Guest-led party_difficulty parity.
- GD-03: Added RivalsPlannerBudget (60 s/30 s) and State::shift_timers(dt) during Civ planner hold.
- GD-06: Added creations.live_swap_guard and 20 s spawn grace.
- GD-07/09/28/51: Blocked downed editors, paced/clamped MSG_DNA_ADD, preserved shared-pool debt and positive Guest editor refunds.
- GD-15/66: Added initiator to start_action_vote, ready==2 veto, vote_toggle_next_stage ready reset +15 s, and 120 s load/editor grace in vote_kick_stuck.
- GD-17/35/41/42/43: Persisted break_notices/inf/protections/ranks/payouts across DC and PersistedWorld, added 60 s post-peace truce, 30 s decline CD, effective_allied_intel, Cancel break / War now, 50 Inf carryover cap, 60 s NPC action CD, hostile-only SmoothOver, $50k Space Inf price, Draft payout caps (150 Food / $4k / $40k) + finisher pick fairness, kPtsGalaxyCore=150, and fair Chronicle::leader() tie-break.
- GD-40: One-time mid-game history pick lock persisted in store and mirrored via K_RECORD flags high nibble, local lock rejection in pick_cards(), single post-pick SpaceGame_SetArchetype allowance, and g_space_since reset on SESSION_STATE.
- GD-67/68: Persisted sporecoop_rivals.txt and sporecoop_own_progress.txt sidecars for Continue handoff and clarified Tribe/Civ away-play notices.

## Verification
- no-fail-run: gameplay/game-design audit cluster verified via tests/rivals_tests.cpp, tests/validate_tests.cpp, tests/cell_rivals_tests.cpp, and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab rivals_presets, rivals_editor_drama, host_pause_rivals (out/lab/20261211-193500), rivals_core, rivals_midgame_history (out/lab/20261211-195738), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
