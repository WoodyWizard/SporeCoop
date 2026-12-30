---
id: BUG-2233
title: Creature Rivals can silently omit a live guest at the world record limits
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-limit
commits: 736ce221
tests: tests/creature_rivals_tests.cpp, tests/store_tests.cpp
switch: none (bounded Creature Rivals persistence and write-rejection rollback invariant; no runtime disable switch)
signature:
docs:
related: BUG-2015, BUG-2170
---

## Report
Creature Rivals reports a successful campaign save but drops the current guest's nest and species state when
its world record reaches a row or byte limit. In the byte-limit case it adds an owner marker without a
corresponding guest. Both cases are below the global 64-player limit of BUG-2170.

## Root cause
mods/coop/creature_rivals.cpp:576-614 merges current slots and historical keys into a sorted map, then
writes only its first 32 keys. A current guest sorting after those keys is skipped. At lines 660-661 the
callback ignores put_world's result before marking owners. player_store.h:487-498 returns false for both
unchanged and oversized records. A rejected record leaves the old data in place and the surrounding save has
no failure signal to roll back the changed markers.

## Fix
Updated `mods/coop/player_store.h`, `mods/coop/store.cpp`, and `mods/coop/creature_rivals.cpp`:
- Added `pstore::Store::put_world_checked` returning `PutStatus::{Unchanged, Changed, Invalid, TooLarge}` so
  callers distinguish unchanged world records from rejected writes, plus `Store::fail_collection` /
  `collection_failed` and `StoreHost::WritePrep::CollectionFailed` so `StoreHost::after_save`, `write_now`,
  and `coop.store save` abort and roll back the entire snapshot atomically on rejected collection writes.
- Updated `creature_rivals::store_save` to reserve active live slots first (host + assigned/held guests), then
  fill remaining capacity within both the 32-player limit and `kMaxRecordBytes` (256 KiB) with offline entries
  ordered by most recent store `seen` descending (tie-broken by key ascending).
- If active rows alone exceed the limit or `put_world_checked` rejects the payload, `store_save` calls
  `st.fail_collection(...)` and skips `store::mark_owners` so no orphan markers are ever written; otherwise it
  derives `"creature.rivals.owner"` markers strictly from the accepted non-host rows.
- Exposed `creature_rivals.cpp` persistence callbacks under `CREATURE_RIVALS_STORE_ONLY` for native tests.

## Verification
- Pre-fix FAIL (`45fc1258`, `tests/creature_rivals_tests.cpp` `test_store_limits_and_markers_bug2233` under
  ASan+UBSan): 26 failures across 32 prior rows + live guest (high-sorting guest and marker both dropped;
  low-sorting guest kept only by key order while evicting wrong offline entry) and 17 prior rows x 512
  relations + live guest (oversized write silently rejected while orphan guest owner marker was written),
  while 31-prior-row and 16-prior-row controls passed.
- Post-fix PASS (`736ce221`, ASan+UBSan): `creature_rivals_tests: all passed` and `store_tests: all passed`,
  verifying 31 and 32 prior rows plus guest (both sort extremes, forward and reverse ages), 16 and 17 prior
  rows with 512 relations each (both sort extremes, forward and reverse ages), exact 1-to-1 owner marker
  coherence (zero orphan markers), `PutStatus::Unchanged` repeat saves succeeding, explicit rejection + full
  snapshot rollback when active rows exceed record limits, `put_world_checked` status discrimination, and
  `store_adopt` recovery.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS),
  `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (bounded Creature Rivals persistence and write-rejection rollback invariant; no runtime disable switch)
- no-fail-run: live Wine lab run pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit
  tests exercising production `creature_rivals.cpp` persistence callbacks, `pstore::Store`, and `StoreHost`.

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
- 2026-12-30: Fixed in 736ce221 on fix/l5a-limit; verified pre-fix FAIL -> post-fix PASS in
  `tests/creature_rivals_tests.cpp` and `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
