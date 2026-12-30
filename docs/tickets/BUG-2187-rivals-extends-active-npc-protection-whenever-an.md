---
id: BUG-2187
title: Rivals extends active NPC protection whenever another player joins
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l6-race
commits: d1c8a1f6
tests: tests/rivals_tests.cpp (test_bug2187_npc_protection_unrelated_joins)
signature:
docs:
related: BUG-1817, BUG-2056
---

## Report
An online player's paid NPC protection can last longer than the advertised 600 seconds when a third player
joins. The amount added depends on the age of the last Rivals snapshot and can accumulate on repeated joins.

## Root cause
mods/coop/rivals.cpp:1662-1674 restores persisted state for everyone on each join. For an existing live
protection at 454-467 it takes the later of its deadline and now plus the old remaining duration. Online
protections tick live only (rivals_logic.h:1820-1833). The persistence snapshot refreshes on broadcast
(rivals.cpp:273-282,574), normally up to five seconds apart at 1559-1562. Restoring it mid-interval silently
adds elapsed time back.

## Fix
Updated `apply_persisted_for_present_players()` and `on_player_join()` in `mods/coop/rivals.cpp` so active live NPC protection deadlines stay authoritative across roster changes:

- Added an optional `only_protection_owner = -1` filter to `apply_persisted_for_present_players()` and removed the `std::max(lp.expires_at, now + pr.remaining_secs)` write so persisted protections are restored only when missing for the target owner and never extend an existing live protection.
- Scoped `on_player_join(id)` to pass the joining player's slot id as `only_protection_owner` (falling back to `-1` only on the first join of an offline-loaded host store before initial host tick) so unrelated joins between periodic broadcasts can neither extend an online player's live deadline nor resurrect an expired protection from a stale persistence snapshot.
- Preserved offline countdown ticking in `PersistedWorld::tick_offline_timers()`, exact remaining-time restoration on owner rejoin, and deliberate owner renewal via `Influence::spend_protect()`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/rivals.cpp` join, leave, and restore paths (`tests/rivals_tests.cpp::test_bug2187_npc_protection_unrelated_joins`); live Wine lab (`rivals_core`, `rivals_history`) deferred to integration pass.
switch: rivals.core (existing master Rivals switch governs this system; no separate protection-restore bug switch needed)
- Pre-fix FAIL (`build/host/asan-ubsan/rivals_tests` `test_bug2187_npc_protection_unrelated_joins`): 6 failed (`1354 passed, 6 failed`): unrelated P2 join at t=104 extended P1's deadline from 700.0 to 704.0, repeated P3 join at t=107 extended it further, both differed from control at t=701, expiry between broadcasts resurrected expired protection on unrelated join, and joins after deliberate renewal and offline-to-host start extended active deadlines.
- Post-fix PASS (`d1c8a1f6`, ASan+UBSan): `rivals_tests: 1360 passed, 0 failed` (final gate `1697 passed, 0 failed`), `rivals_equivalence_tests`, `wire_golden_tests`, `wire_tests`, and `validate_tests` all pass, verifying repeated unrelated joins between broadcasts, post-expiry join non-resurrection, offline countdown + rejoin restore, deliberate renewal, and offline-to-host startup.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in `d1c8a1f6` on `fix/l6-race`; verified pre-fix FAIL (6 failed) -> post-fix PASS in `tests/rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
