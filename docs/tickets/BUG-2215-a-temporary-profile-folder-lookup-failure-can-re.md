---
id: BUG-2215
title: A temporary profile folder lookup failure can replace an existing world store with an empty snapshot
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-read
commits: 963460de
tests: tests/store_tests.cpp
switch: store.unreadable_kept
signature:
docs:
related: BUG-1424, BUG-1149
---

## Report
When opening a known campaign, a transient failure resolving the profile directory can make the next
successful save discard an offline player's progress. The store can be overwritten without having read a
single byte of its prior contents.

## Root cause
mods/coop/store.cpp:52-72 returns an empty path when the profile directory is unavailable. At 254-258
read_world_cb maps an empty path to Missing. In mods/coop/player_store.h:762-795 the host opens an empty
store as if the file had never existed. The fast path at 817-826 skips a later lookup of the same slot and
after_save at 859-878 proceeds with collection. A recovered path then allows write_now in store.cpp:337-361
to replace the file.

## Fix
Added `pstore::resolve_world_path` and `pstore::read_resolved_world` in `mods/coop/player_store.h` and guarded
`StoreHost::open_world` against empty world keys. Updated `root`, `file_of`, and `read_world_cb` in
`mods/coop/store.cpp` so an unavailable profile root or unresolved world path records the lookup error,
increments `g_unreadable_n`, and returns `pstore::Got::Unreadable` instead of `Got::Missing`. `StoreHost`
now keeps the store closed, does not cache an empty bind, retries after lookup recovery (via `tick` backoff
or directly on `after_save`), and still initializes genuinely new slots cleanly when path resolution succeeds
and the file is confirmed absent.

## Verification
- Pre-fix FAIL (`d7cc4b05`, ASan+UBSan probe against production `root`, `file_of`, `read_world_cb`, and
  `StoreHost`): `scenario=1` (single transient profile lookup failure) printed
  `first_open=1 reads=0 written=1 offline_record=0 -> FAIL` (`exit_code=1`), while adjacent controls
  `scenario=0` (normal open, `offline_record=1`), `scenario=2` (temporary file read error, `offline_record=1`),
  and `scenario=3` (genuinely new slot, `first_open=1`) all passed.
- Post-fix PASS (`963460de`, `tests/store_tests.cpp` `test_profile_lookup_failure_bug2215` under ASan+UBSan):
  compiled and ran production `store::read_world_cb`, `pstore::read_resolved_world`,
  `pstore::resolve_world_path`, and `pstore::StoreHost`. Verified transient lookup failure stays closed with
  zero disk reads and preserves offline progress after tick recovery or save-driven recovery, stale pending
  writes drop on slot switch during lookup failure, and normal open, temporary read error, and genuinely new
  slot controls all pass (`store_tests: all passed`).
- Build and lint PASS: `make -j$(nproc) coop` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), and `python3 tools/labimpact.py --check` (0 unclassified).

## History
- 2026-12-29: Opened during the architecture review of c4c41e0d.
- 2026-12-30: Fixed in 963460de on fix/l3-read; verified FAIL -> PASS with `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
