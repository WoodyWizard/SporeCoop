---
id: BUG-2162
title: Adventure leadership changes let captains count the same Move To landmark twice
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-run
commits: 61fd998d
tests: tests/adventure_tests.cpp
signature:
docs:
related: BUG-2100, BUG-1789
---

## Report
In a Move To goal requiring two distinct landmarks, let one captain visit a landmark, switch leaders and have a
different captain visit that same landmark. The shared journal can reach two credits with just one distinct
landmark.

## Root cause
The K_PROPOSE_DELTA path at adventure.cpp:5686-5690 relies on GoalVisitedTracker for per-object uniqueness. A
received K_COMMIT carries object_id but guest processing at 5708-5723 does not retain a set of credited objects.
Both reset_guest_run_state and host_start_fresh_run clear g_goal_visited (1385 and 1932). The seed loop restores
the count without reconstructing the visited set. The next leader can therefore accept a duplicate positive
delta from a different captain. The distinct-object rule is documented in adventure_logic.h:1124-1149 and
tests/adventure_tests.cpp:2233-2245.

## Fix
Moved authoritative visited-object tracking into `HostJournal::visited` and `GuestJournal::visited_objects` in
`mods/coop/adventure_logic.h` so `HostJournal::commit_goal()` and `HostJournal::commit_goal_delta()` enforce
MoveTo/Give distinct-object uniqueness directly, preserve credited object IDs across journal compaction past
`kMaxEntries` (4096), clear automatically on fresh runs, and transfer scoped to the current act via
`GuestJournal::take_handoff_visited()` and `HostJournal::adopt_visited()` on same-mission promotion. Added an
optional backward-compatible `GoalVisitedTracker::write_tail()` / `read_tail()` suffix on `K_WELCOME` (writing
zero bytes when empty so 0.8.15 readers stay compatible) so surviving followers and late-joining visitors
reconstruct credited object IDs across multiple handoffs and compacted journals. Also guarded live-play leader
`h_CreditGoal` in `mods/coop/adventure.cpp` against already-visited objects before calling `o_CreditGoal`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`) and an isolated production `adventure.cpp` handoff probe compiling `apply_leader_info`, `K_HELLO`/`K_WELCOME`, and `K_PROPOSE_DELTA`; live Wine lab (`adventure_duo`, `adventure_shared`) queued for integration pass.
switch: none (per-run, per-act, per-goal distinct-object uniqueness invariant across compaction and handoff)
- Pre-fix FAIL (`c66edcba`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2162_move_to_visited_handoff_and_compaction` and production `adventure.cpp` probe): 2 FAILED (`leader0.commit_goal_delta(move_a, 1) == nullptr`, `goal_counts == 1u`); production probe reported `kind=1 pause=0 handoff=1 second_obj=1234 after_second=2` (revisited landmark 1234 counted twice after handoff).
- Post-fix PASS (`61fd998d`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` and production `adventure.cpp` probe): production probe reports `kind=1 pause=0 handoff=1 late_vis1234=1 second_obj=1234 after_second=1` and `second_obj=2345 after_second=2`; unit suite passes double handoff (`0 -> 1 -> 2`), compaction beyond `kMaxEntries` (4096) with late-joiner reconstruction and subsequent promotion, act/slot/Give scoping, fresh-run reset letting A count again, legacy 0.8.15 `K_WELCOME` compatibility, and strict tail truncation/tag rejection (`adventure_tests: ALL OK`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `wire_tests`, `wire_golden_tests`, `validate_tests`, `npc_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in 61fd998d on fix/l4b-run; verified with ASan+UBSan unit tests, production adventure.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
