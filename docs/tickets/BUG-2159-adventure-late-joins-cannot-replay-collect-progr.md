---
id: BUG-2159
title: Adventure late joins cannot replay Collect progress seeded after a leader change
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-run
commits: c66edcba
tests: tests/adventure_tests.cpp
signature:
docs:
related: BUG-1474, BUG-1789, BUG-2158
---

## Report
A follower has already applied the first of two Collect credits. Change the adventure leader to that follower
and let a new captain join before the next pickup. The new leader retains 1/2 while the newcomer receives no
record of that progress. This case needs no pause or pending message.

## Root cause
host_start_fresh_run at adventure.cpp:1908-1922 seeds goal_counts from the live counters.
HostJournal::seed_goal_count in adventure_logic.h:1574-1586 updates the counter without creating a replay entry.
The handoff publishes confirmed Bring values at adventure.cpp:6160-6169. For Collect the K_HELLO response at
5585-5598 can contain a zero sequence WELCOME and empty replay even with a nonzero counter. Repeated requests
cannot recover a missing journal entry before another change to this goal.

## Fix
Extended `HostJournal::adopt_collect()` and added `merge_native_collect_goal()` in `mods/coop/adventure_logic.h`,
wired into `apply_leader_info()` (`mods/coop/adventure.cpp`). During promotion, nonzero native Collect rows in
the current act are merged with confirmed Collect progress (preserving full `GoalData` metadata), appended to
`g_host_journal` as replayable absolute entries after the promotion `K_WELCOME`, and broadcast via
`send_journal_entry()`. Existing followers already at the target count apply absolute targets idempotently
(`credit_goal_steps == 0`, zero double credit) while late-joining visitors and repeated promotions replay the
exact Collect count and metadata without requiring another pickup.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`) and an isolated production `adventure.cpp` handoff probe compiling `apply_leader_info`, `host_start_fresh_run`, and `K_HELLO`/`K_COMMIT` dispatch; live Wine lab (`adventure_duo`, `adventure_shared`) queued for integration pass.
switch: none (journal replay completeness invariant during leader promotion)
- Pre-fix FAIL (`4b670d35`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2159_collect_handoff_late_join_replay` and production `adventure.cpp` probe): 5 FAILED (`leader1.next_seq >= 1u`, `replay_for_v3.size() == 1u`, `av3.kind == ApplyGoal`, `v3_native == 1u`, `f2_native == 1u && v3_native == 1u`); production probe reported `kind=7 pause=0 handoff=1 native=1 leader=1 seq=0 late=0`.
- Post-fix PASS (`c66edcba`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` and production `adventure.cpp` probe): `kind=7 pause=0 handoff=1 native=1 leader=1 seq=1 late=1 restore_jobs=0 after_second=2`; late-joining Visitor 3 receives `1/2` with full metadata (`target`, `secondary`, `required`), surviving Follower 2 stays at `1/2` with zero double credit, repeated promotion (`Leader 0 -> Leader 1 -> Leader 2 -> Visitor 4`) preserves count and metadata with no double credit, and native-seeded fallback / zero-count controls pass (`adventure_tests: ALL OK`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `wire_tests`, `wire_golden_tests`, `validate_tests`, `npc_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in c66edcba on fix/l4b-run; verified with ASan+UBSan unit tests, production adventure.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
