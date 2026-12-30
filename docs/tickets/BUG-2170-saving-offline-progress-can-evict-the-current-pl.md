---
id: BUG-2170
title: Saving offline progress can evict the current player at the world record limit
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-limit
commits: 45fc1258
tests: tests/own_progress_tests.cpp, tests/store_tests.cpp
switch: none (store activity tracking and staged pruning invariant; no runtime disable switch)
signature:
docs:
related: BUG-1149, BUG-1469
---

## Report
With own progress enabled, open a world containing the host and 63 historical guests. One new guest reports Cell
food 345. A save followed by a fresh parse can lose the active guest while retaining all 63 offline guests.
Repeated eviction and reinsertion of offline rows can also discard unrelated feature records for multiple
players in one collection.

## Root cause
mods/coop/own_progress.cpp:304-332 imports offline rows. recs_save at 334-350 then writes every sane record in
sorted key order with the same current time. player_store.h:439-447 refreshes seen even for an unchanged record,
and prunes immediately on each insertion. Its prune at 580-590 removes a whole player. A pruned guest still
present in g_recs can be inserted again later in the same loop with progress only. When every remaining guest
has the same timestamp, key order wins over recent participation. This breaks the oldest-first policy at
player_store.h:47.

## Fix
Separated real player activity from collection writes and staged player-cap pruning across `mods/coop/player_store.h`,
`mods/coop/store.cpp`, and `mods/coop/own_progress.cpp`:
- In `pstore::Store`: added `CollectScope` (`begin_collect`/`finish_collect`), `protect_player`, `was_pruned`,
  and `touch`; updated `put_checked` / `put` to never bump `seen` on unchanged records, to accept `touch_seen`,
  and to defer `prune()` while a collection scope is active so `prune()` runs once on the final roster while
  protecting `"host"` and connected players before evicting the oldest eligible offline entry.
- Updated `Store::mark_owners` and `store::mark_owners` to stage marker edits, protect connected players,
  preserve historical `seen` for offline owners, and avoid resurrecting already-pruned offline rows.
- Updated `store::collect()` to wrap the multi-feature collection pass in a single `CollectScope`, protect
  connected session players, and call `touch()` for connected players only after feature collection.
- Updated `mods/coop/own_progress.cpp` to track mutated records in `g_recs_dirty`, skip untouched offline rows
  in `recs_save`, stage writes in a `CollectScope`, protect connected players, and avoid resurrecting evicted
  offline rows across repeat saves and same-slot reopens.

## Verification
- Pre-fix FAIL (`c51a941c`, ASan+UBSan):
  - `tests/own_progress_tests.cpp` (`capacity_eviction_bug2170`): 2385 failure(s) including 12 losses of the
    active 345-food row, 10 losses of unrelated `"other"` feature records, 15 wrong-eviction checks, and 2293
    corrupted offline `seen` timestamps across 63, 64, and 65 candidates in both key orders and age directions.
  - `tests/store_tests.cpp` (`test_activity_vs_collection_bug2170`): 259 FAILED (unchanged `put_checked` and
    offline `mark_owners` bumped `seen`, active owner evicted in 2 cases, oldest offline kept in 3 cases,
    unrelated `"other"` records lost, and 248 offline `seen` corruptions).
- Post-fix PASS (`45fc1258`, ASan+UBSan): `own_progress_tests: 0 failure(s)` and `store_tests: all passed`,
  covering 63, 64, and 65 candidates in both key orders and both age directions, multiple features (`progress`,
  `"other"`, `"civ.owner"`), connected-guest protection when `now` lags historical timestamps, repeat saves
  before and after reload, second-guest eviction of the second-oldest offline row, and staged multi-feature
  `CollectScope` protection of a connected-but-unchanged oldest player.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS),
  `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (store activity tracking and staged pruning invariant; no runtime disable switch)
- no-fail-run: live Wine lab control (`own_progress_rejoin`) pending; pre-fix FAIL and post-fix PASS proved
  via native ASan+UBSan unit tests exercising production `own_progress.cpp`, `pstore::Store`, and `StoreHost`.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in 45fc1258 on fix/l5a-limit; verified pre-fix FAIL -> post-fix PASS in
  `tests/own_progress_tests.cpp` and `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
