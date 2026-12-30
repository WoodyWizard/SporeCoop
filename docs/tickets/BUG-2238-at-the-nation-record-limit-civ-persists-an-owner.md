---
id: BUG-2238
title: At the nation record limit Civ persists an owner marker without the matching claim
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-limit
commits: 674b8337
tests: tests/civ_rivals_tests.cpp
switch: none (single bounded ordered selection for Civ nation persistence and markers; no runtime disable switch)
signature:
docs:
related: BUG-1581, BUG-2232, BUG-2233
---

## Report
A successful host save can persist a civ.rivals_nation owner marker while omitting that player's claim from
civ.rivals_nations. This occurs with 32 existing keys and a new guest whose key sorts after them. It does not
require 33 simultaneously connected players.

## Root cause
mods/coop/civ_rivals_logic.h:218-236 keeps NationMemory by player key. civ_rivals.cpp:2302-2309 merges persisted
keys with those already present. The v1 codec at civ_rivals_logic.h:2783-2805 takes at most the first 32 keys in
map order for the claim and its specialty masks. civ_rivals.cpp:2326-2335 independently derives markers from
every unbounded input key.

## Fix
Updated `mods/coop/civ_rivals_logic.h` and `mods/coop/civ_rivals.cpp`:
- Added `select_saved_nations_for_store(...)` and the `write_saved_nations(net::Writer&, const std::vector<SavedNationRow>&)`
  overload in `mods/coop/civ_rivals_logic.h` to compute one canonical bounded ordered selection (`<= 32` rows),
  prioritizing live assignments (`live_keys` and `"host"`) first and retaining historical entries by most recent
  store activity (`seen` descending, tie-broken by key ascending), then sorting retained rows by key ascending
  so `0x53` (`starting_specialty_picked`) and `0x4C` (`spec_pick_locked`) bitmasks align 1-to-1 with
  `read_saved_nations`.
- Updated `save_nations_to_store` in `mods/coop/civ_rivals.cpp` to supply that single bounded ordered selection
  to `write_saved_nations`, write via `put_world_checked` (failing collection and skipping markers on rejection),
  and derive `"civ.rivals_nation"` owner markers strictly from the exact selected keys.

## Verification
- Pre-fix FAIL (`736ce221`, `tests/civ_rivals_tests.cpp` `test_nation_record_limit_and_markers_bug2238` under
  ASan+UBSan): 24 failures across all four 32-historical-key cases (guest sorting last lost its claim while
  retaining an orphan `civ.rivals_nation` marker, failing reload, specialty flags, and reconnect reclaim; guest
  sorting first persisted 33 owner markers for 32 claims and evicted by key order rather than age), while all
  four 31-historical-key adjacent controls passed.
- Post-fix PASS (`674b8337`, `tests/civ_rivals_tests.cpp` under ASan+UBSan): `civ_rivals_tests: all passed`,
  verifying 31 and 32 historical keys plus a guest at either sort extreme (first and last), forward and reverse
  historical ages, host + 31 historical + guest (33 candidates -> 32 claims, 31 non-host markers, no host
  marker), both specialty flags (`starting_specialty_picked` and `spec_pick_locked`) per row after parse,
  1-to-1 claim-to-marker membership, reconnect reclaim by `pol_id`, capital position fallback, and `by_name`,
  plus single-key and full intentional deletion after parse.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0
  problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS),
  `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (single bounded ordered selection for Civ nation persistence and markers; no runtime disable switch)
- no-fail-run: live Wine lab control (`rivals_civ`) pending; pre-fix FAIL and post-fix PASS proved via native
  ASan+UBSan unit test exercising production `civ_rivals.cpp` callbacks, `civ_rivals_logic.h` codec, and
  `pstore::StoreHost`.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 674b8337 on fix/l5a-limit; verified pre-fix FAIL -> post-fix PASS in
  `tests/civ_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
