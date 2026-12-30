---
id: BUG-2193
title: A fourth finisher can win a Rivals race when second place leaves before first
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l6-race
commits: 85be21f8
tests: tests/rivals_tests.cpp (test_bug2193_race_departure_order_rank1), tests/rivals_equivalence_tests.cpp (test_shared_race_catchup_2p_3p_4p)
signature:
docs:
related: BUG-1694, BUG-1798, BUG-2056
---

## Report
In a four-player Rivals race, guests 1, 2 and 3 finish in order. Guest 2 disconnects and then guest 1
disconnects during catch-up. Guest 3 remains connected but the host finishing last can take first place, 100
Chronicle points and the winner slot. Reversing only the two disconnects preserves guest 3's win.

## Root cause
mods/coop/rivals.cpp:1698-1718 calls clear_player_slot on every departure. Race::clear_player in
rivals_logic.h:1136-1167 leaves a hole at second after guest 2 leaves. When first leaves it decrements third
once, leaving guest 3 at rank 2 as winner with rank1_claimed false. report_complete at 1187-1228 then assigns
first place and replaces the winner. rivals.cpp:2015-2041 scores and dispatches that result.

## Fix
Updated `Race::clear_player()` in `mods/coop/rivals_logic.h` to compact remaining finishers into dense `1..N` ranks preserving finish order whenever any finished player departs:

- Collects all remaining slots with `finish_rank > 0`, sorts them by `(finish_rank, slot)`, and when `cleared_rank > 0` renumbers them `1..count` with `winner = order[0]` and `rank1_claimed = true`.
- Eliminates rank holes created when 2nd place leaves before 1st (or while 1st remains), ensuring the earliest remaining finisher always owns rank 1 and later finishers receive the exact next placement and Chronicle points (60 for 2nd, 35 for 3rd, never stealing 1st / 100).
- Preserves the empty finish list reset (`winner = 255`, `rank1_claimed = false`, catch-up cleared) when all finishers depart.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/rivals_logic.h` and `mods/coop/rivals.cpp` (`on_player_leave`, `report_stage_complete`) in `tests/rivals_tests.cpp` and `tests/rivals_equivalence_tests.cpp`; live Wine lab (`rivals_core`) deferred to integration pass.
switch: rivals.core (existing master Rivals switch governs race rank accounting; no separate rank-compaction switch needed)
- Pre-fix FAIL (`build/host/asan-ubsan/rivals_tests` `test_bug2193_race_departure_order_rank1`): 20 failed (`1544 passed, 20 failed`): dropping 2nd then 1st left original 3rd at rank 2 with `rank1_claimed = false` so 4th finisher took rank 1, winner slot, and 100 points instead of 60; dropping 2nd while 1st remained also let 4th finisher jump into rank 2 ahead of 3rd.
- Post-fix PASS (`85be21f8`, ASan+UBSan): `rivals_tests: 1564 passed, 0 failed` (final gate `1697 passed, 0 failed`), `rivals_equivalence_tests: 910 passed, 0 failed`, `wire_golden_tests`, `wire_tests`, and `validate_tests` all pass, covering drop 2nd->1st, 1st->2nd, drop 2nd while 1st stays, exhaustive enumeration of all 15 one/two/three-player departure orders from `{1,2,3}`, and empty finish list reset.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in `85be21f8` on `fix/l6-race`; verified pre-fix FAIL (20 failed) -> post-fix PASS in `tests/rivals_tests.cpp` and `tests/rivals_equivalence_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
