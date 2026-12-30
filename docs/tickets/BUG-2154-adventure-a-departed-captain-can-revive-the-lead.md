---
id: BUG-2154
title: A departed Adventure captain can revive the leader through a lingering puppet
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-run
commits: fc9a8bd9
tests: tests/adventure_tests.cpp
signature:
docs:
related: BUG-1816, BUG-2050
---

## Report
In a three-player adventure, let one captain leave the mission while staying connected to the co-op session. A
leader downed near that captain can recover without spending a shared life even when the remaining teammate is
far away.

## Root cause
The departure handler removes the visitor and clears the active bit (adventure.cpp:6217-6220, 1561-1564). The
refresh at 1201-1244 explicitly excludes departed puppets. The recovery search at 5288-5305 checks downed state,
listing and death, but never requires party membership. It can still use a listed puppet from the previous
update. The callback in coop.cpp:3834-3837 uses puppet_now, which checks object and world lifetime in
puppets.cpp:590-599. Neither of those checks implies mission membership.

## Fix
Added `PartyLivesState::is_active()` and `adventure::is_rescue_candidate(party, visitors, self_pid, candidate_pid)`
in `mods/coop/adventure_logic.h` requiring `candidate_pid != self_pid`, `party.is_active(candidate_pid)`,
`!party.is_downed(candidate_pid)`, and `visitors.departed.count(candidate_pid) == 0`. Wired
`is_rescue_candidate()` into `tick_captain_respawn()` in `mods/coop/adventure.cpp` before measuring rescue
distance or choosing `nearest_pup` for respawn relocation. Also excluded departed peers from the host election
loop in `refresh_party_active_members()` and from guest-leader `is_leader_of()`. Re-entry restores rescue
eligibility once a valid `K_HELLO` welcome clears `departed` and refreshes `active_mask`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`) and an isolated production `adventure.cpp` probe compiling `refresh_party_active_members` and `tick_captain_respawn`; live Wine lab (`adventure_duo`, `adventure_shared`) queued for integration pass.
switch: none (membership invariant fix filtering departed and inactive candidates before rescue distance and respawn destination selection)
- Pre-fix FAIL (production `mods/coop/adventure.cpp` probe under ASan+UBSan): with captain 0 downed at x=10, departed captain 1 lingering 1 m away (active_mask=5), and present captain 2 at x=40, `tick_captain_respawn(10.55, 3)` falsely revived captain 0 to 50 HP with 4 lives (`downed=0`); with departed captain 1 lingering 15 m away and present captain 2 at x=50, auto-respawn at 5.1 s relocated to departed captain 1 (`x=26.5`) instead of captain 2 (`g_fail=6`). Present teammate control at 1 m passed.
- Post-fix PASS (`fc9a8bd9`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2154_departed_captain_rescue_filter` and production `adventure.cpp` probe): departed lingering puppet at 1 m leaves leader downed (`active=5 hp=1 downed=1 lives=4`) until auto-respawn at 5.1 s (`lives=3 x=41.5` near present captain 2); departed puppet at 15 m relocates to present captain 2 (`x=51.5`); inactive and downed peers are excluded; present teammate revives at 0.55 s (`hp=50 lives=4`); re-entry via valid `welcome()` restores eligibility (`g_fail=0`, `adventure_tests: ALL OK`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `wire_tests`, `wire_golden_tests`, `validate_tests`, `npc_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in fc9a8bd9 on fix/l4b-run; verified with ASan+UBSan unit tests, production adventure.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
