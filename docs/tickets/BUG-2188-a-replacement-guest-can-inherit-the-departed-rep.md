---
id: BUG-2188
title: A replacement guest can inherit the departed reporter exception on a delayed DNA goal
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-social
commits: fa0c4d00
tests: tests/social_tests.cpp (test_bug2188_owed_goal_reporter_exemption)
signature:
docs:
related: BUG-0205, BUG-0422, BUG-1809, BUG-2185
---

## Report
In Creature Together with individual progression, the host receives a species
goal while its avatar is unavailable. If the reporter leaves and another player
takes the same slot before the host returns, that newcomer gets the reporter's
exception to the live progression check. The host can send DNA to the replacement
even before its first report.

## Root cause
mods/coop/social.cpp:3956-3972 stores the source slot in OwedGoal. Player cleanup
at 1989-2011 does not invalidate this attribution. The later payout at 3417-3439
passes the old slot as include_guest. share_own_progress_goal at 891-905 accepts
that slot without live_dna. A missing peer state passes the earlier not-elsewhere
check (host_world.h:187-190). own_progress.cpp:1003-1015 sends a direct gain.
This has a longer lifetime than the one-frame solo event in BUG-2185 and the
team reward still belongs to the remaining eligible teammates.

## Fix
Bound each delayed `OwedGoal` in `mods/coop/social.cpp` to `social_logic::OwedGoalReporter` (original slot, `SlotToken` incarnation, and stable `Session::player_key`), with portable recipient resolution in `mods/coop/social_logic.h`.

- `OwedGoalReporter::resolve_exempt_slot()` grants the unreported-peer exemption at delayed payout only if the same continuous incarnation still occupies the slot or a currently connected, same-world guest matches the original non-empty `player_key` (covering legitimate rejoin in the same or another slot).
- `OwedGoalReporter::same_occupant_elsewhere()` checks `peer_elsewhere` only against the original continuous incarnation so an elsewhere replacement guest in the freed slot cannot suppress valid team payout.
- `select_own_progress_goal_recipients()` filters out elsewhere peers while preserving ordinary `live_dna` team credit, host credit, and `host_goal_pay()` deduplication even after the reporter disconnects.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/social_tests.cpp`); live network delivery and final balance check (`dna_own_away_editor`) queued for integration pass.
switch: core.away_goal (existing BUG-0205 switch; participant-identity binding on the reporter exemption is an unconditional invariant)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/social_tests`): `test_bug2188_owed_goal_reporter_exemption()` aborted with `Assertion 'credited[1] == 0 && credited[2] == 25 && credited[3] == 0' failed` (exit 134) because unreported replacement B in slot 1 received 25 DNA.
- Post-fix PASS (`fa0c4d00`, ASan+UBSan): `social_tests: OK`, verifying replacement B (with or without keys, and when elsewhere) gets 0 while valid live teammate gets 25 once, genuine rejoin of reporter A in slot 1 or slot 3 receives 25 once, disconnected reporter preserves team credit, same continuous reporter moving elsewhere is skipped, and repeated goal pays 0 additional DNA.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py` (0 problems), `re_lint.py` (0 problems), `docs_lint.py` (0 problems), `labimpact.py --check`, `msg_manifest.py check`, `refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `fa0c4d00` on `fix/l5b-social` and verified with ASan+UBSan `social_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
