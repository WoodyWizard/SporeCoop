---
id: BUG-2230
title: An earlier world state row can replace a newer guest target after delivery reordering
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-state
commits: dd310bfc
tests: tests/net_tests.cpp (test_bug2230_wsync_row_ordering_and_rebind), tests/validate_tests.cpp (test_bug2230_wsync_freshness_units), tests/wire_tests.cpp (test_wsync_wire), tests/wire_golden_tests.cpp (test_wsync_golden)
signature:
docs:
related: BUG-1748, BUG-2213
---

## Report
A guest can apply an older host value after already receiving a newer value for the same world state row. With
host values 10 then 20, delivery in reverse order changes the next guest target to 10. A later refresh restores
20 in this example.

## Root cause
mods/coop/wsync.cpp:2095-2148 writes the mode and row payloads without a host revision.
net/connection.cpp:421-435 accepts a distinct late packet within its receive window. wsync.cpp:2220-2264
replaces the target and records local arrival time. The check at 2154-2185 validates mode and age but cannot
distinguish which target the host produced last.

## Fix
Extracted the `MSG_WSTATE` wire codec, batch builder, and row acceptance engine into `mods/coop/wsync.h`
(wired directly from `mods/coop/wsync.cpp` and locked under `npc` via `WIRE_FILES(npc, "wsync.h")` in
`mods/coop/net/messages.def` / `mods/coop/net/messages.lock`).

- Appended a backward-compatible optional trailer after the legacy `n` rows (`u16` magic `0x5753`, `u8` version `1`,
  `u8` flags with bit 0 `kTrailerHasRev`, `u32 world_gen`, `u32 rev`). Legacy `<= 0.8.15` guests stop after the
  `n`-th row and ignore trailing bytes; legacy hosts without the trailer remain accepted when a guest row is unbound.
- `build_batches()` advances `HostSeq::rev` once per emission and stamps every split datagram of that tick with
  the same `(world_gen, rev)`; `reset_world_state()` increments `HostSeq::world_gen`, resets `HostSeq::rev`, and
  clears guest `GuestRowState` caches on session end and world change.
- `accept_replace_row()` enforces per-world, per-row freshness using unsigned modular rollover (`seq_newer`) so
  disjoint rows in separate split batches remain independent, reordered or duplicate rows are dropped (including
  gating immediate `cell_spend_ack` / `cell_spent_own` callbacks), newer `world_gen` rebinds cleanly, and old-world
  stragglers are rejected.
- `accept_merged_herd_evo()` tracks per-nest freshness (`entry_revs`) on merged `herd_evo` rows so reordered windows
  never roll back an evolved nest while still accepting unseen disjoint nests from earlier windows.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan exercising production `wsync.h` / `wsync.cpp` codecs and row acceptance over real `net::Connection` (`tests/net_tests.cpp`, `tests/validate_tests.cpp`, `tests/wire_tests.cpp`, `tests/wire_golden_tests.cpp`); live Wine lab (`cell_food_ack`) queued for integration pass.
switch: none (unconditional per-world, per-row freshness invariant with backward-compatible optional trailer; legacy peers stay interoperable without a runtime disable switch)
- Pre-fix FAIL (ASan+UBSan against unmodified 0.8.15 `wsync` behavior): `validate_tests` reported `7 FAILED` (missing trailer, stale value 10 replacing 20); `net_tests_asan --only test_bug2230_wsync_row_ordering_and_rebind` reported `FAILED (8)` reproducing reversed 20->10 rollback, duplicate re-acceptance, split-batch Row B rollback (200->100), merged `herd_evo` nest downgrade, rollover pre-wrap overwrite, and old-world straggler overwrite.
- Post-fix PASS (`dd310bfc`, ASan+UBSan): `validate_tests` (`validate tests OK`), `wire_tests` (`ALL OK`), `wire_golden_tests` (all checks passed), `make unit-net` (8 shards + `net_runner_selftest` + `fakepeer_check`), and `make test-asan` (8 shards + `--nofix` + `--old-dbbf` + `--old-refpack`) all pass.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in `dd310bfc` on `fix/l5a-state` and verified with ASan+UBSan `net_tests`, `validate_tests`, `wire_tests`, `wire_golden_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
