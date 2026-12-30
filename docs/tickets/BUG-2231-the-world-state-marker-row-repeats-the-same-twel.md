---
id: BUG-2231
title: The world state marker row repeats the same twelve spots and never reaches later markers
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-state
commits: 143ca20a
tests: tests/net_tests.cpp (test_bug2231_wsync_marker_paging), tests/validate_tests.cpp (test_bug2231_marker_paging_and_completeness), tests/wire_tests.cpp (test_wsync_wire), tests/wire_golden_tests.cpp (test_wsync_golden)
signature:
docs:
related: BUG-0740, BUG-1748
---

## Report
When more than twelve tracked Tribe markers remain eligible in a stable table, repeated snapshots omit every
marker after the first twelve. A late marker need not reach the guest even with no packet loss.

## Root cause
mods/coop/wsync.cpp:1738-1773 can track tables larger than the marker budget. r_marker at 1783-1804 scans from
the beginning every time and ignores the rest after kMarkerRows entries. The batching at 2100-2148 only splits
between rows, so it cannot recover those entries. The guest removal rule at 1897 already treats a full row as
possibly partial.

## Fix
Implemented generation-based marker paging and completeness assembly in `mods/coop/wsync.h` and `mods/coop/wsync.cpp`
(rebased `npc` wire lock in `mods/coop/net/messages.lock`).

- `collect_eligible_markers()` / `r_marker()` collects all eligible tracked spot records sorted by stable cell key
  and deduplicated (bounded by the 256-record spot table ceiling) instead of truncating after `kMarkerRows` (12).
- `build_batches()` bumps `HostSeq::marker_gen` whenever the sorted marker set changes and emits bounded pages of
  at most `kMarkerRows` (12) entries, attaching optional trailer flag 2 (`kTrailerHasMarkerPage`: `u32 page_gen`,
  `u16 page_index`, `u16 page_count`). Page 0 uses row id 15 (`kRowMarker`) and continuation pages (`page_index >= 1`)
  use row id 20 (`kRowMarkerPage`) so `<= 0.8.15` guests safely skip continuation pages without overwriting page 0
  or falsely releasing markers. `host_tick()` commits `g_host[i].sent` only after every page batch is sent.
- `accept_marker_row()` assembles pages per `(world_gen, page_gen)`: partial sets merge additively without erasing
  other markers (`complete = false`), full sets rebuild the exact sorted table and mark `complete = true` (including
  for 0 and exactly 12 markers), older generations/worlds are dropped, and legacy hosts without page metadata retain
  the `< kMarkerRows` completeness fallback. `s_marker()` / `markers_to_release()` only infer deletions when
  `complete == true`, and `marker_task()` clears retry count on release so a re-created marker can be placed again.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan exercising production `wsync.h` / `wsync.cpp` marker collection, paging, assembly, and removal planning over real `net::Connection` (`tests/net_tests.cpp`, `tests/validate_tests.cpp`, `tests/wire_tests.cpp`, `tests/wire_golden_tests.cpp`); live Wine lab (`tribe_attack_marker_rejoin`) queued for integration pass.
switch: wsync.tribe_marker (existing BUG-0740 row switch governs the marker row; no separate paging disable switch needed)
- Pre-fix FAIL (ASan+UBSan against pre-fix 12-entry truncation): `validate_tests` reported `2 FAILED` (`m13.size() == 13`, `batches.size() == 2`); `net_tests_asan --only test_bug2231_wsync_marker_paging` reported `FAILED (50)` reproducing 12-entry incompleteness, omission of markers > 12 in both table orders (13 and 27 markers), missed 13->12 deletion, and missing multi-page generation batches.
- Post-fix PASS (`143ca20a`, ASan+UBSan): `validate_tests` (`validate tests OK`), `wire_tests` (`ALL OK`), `wire_golden_tests` (all checks passed), `make unit-net` (8 shards + `net_runner_selftest` + `fakepeer_check`), and `make test-asan` (8 shards + `--nofix` + `--old-dbbf` + `--old-refpack`) all pass, confirming convergence for 0, 11, 12, 13, and 27 markers across forward/reverse table and packet orders, lost-page partial retention and refresh recovery, deletions (13->12, 27->25, 12->0), world change isolation, and legacy 0.8.15 guest/host compatibility.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in `143ca20a` on `fix/l5a-state` and verified with ASan+UBSan `net_tests`, `validate_tests`, `wire_tests`, `wire_golden_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
