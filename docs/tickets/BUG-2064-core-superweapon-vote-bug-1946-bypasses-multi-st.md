---
id: BUG-2064
title: core: superweapon vote BUG-1946 bypasses, multi-stuck kick spam, GD-67 handoff restore, tier-guard bypasses, and empty kick reason loop
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 86b1dbd9
tests: make test
signature:
docs:
related:
---

## Report
vote.cpp skipped editing/away guests during superweapon votes, had unreachable solo-superweapon check, and shared one static asked_id in vote_kick_stuck(); world.cpp only loaded sporecoop_rivals.txt in continue_coop_pick() and never parsed sporecoop_own_progress.txt; creations.cpp skipped tier-guard on kCell and Brain>=1 kCreature, and on_player_leave aborted host kOwnDesign receives; Session::kick(id, '') never disconnected peers and incremented lim_.kicks every frame.

## Root cause
Code inspection of vote.cpp, world.cpp, creations.cpp, and net/session.cpp verified all 5 defects.

## Fix
Closed all 3 BUG-1946 superweapon bypasses and replaced static asked_id with per-player g_vote_stuck_asked map; unified GD-67 handoff loading across continue, direct Galaxy load, and host-from-world + implemented sporecoop_own_progress.txt parsing/seeding; enabled tier-guard for kCell and Brain>=1 kCreature and fixed on_player_leave kOwnDesign filter; defaulted empty kick reasons to 'kicked' in Session::kick/limits.

## Verification
PASS: make test (net_tests empty-reason Session::kick regression test, core_tests, ASan/UBSan).
no-fail-run: audit fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
