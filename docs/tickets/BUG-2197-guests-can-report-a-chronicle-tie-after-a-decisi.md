---
id: BUG-2197
title: Guests can report a Chronicle tie after a decisive stage win leaves the 32-row history
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l6-race
commits: 66090de6
tests: tests/rivals_tests.cpp (test_bug2197_chronicle_tiebreak_replication), tests/rivals_equivalence_tests.cpp (test_shared_chronicle_eviction_and_slot_reuse), tests/wire_golden_tests.cpp (test_wire_rivals)
signature:
docs:
related: BUG-1817, BUG-2097
---

## Report
At equal Chronicle totals the host can show a winner and guests a tie after the deciding stage victory falls out
of the most recent 32 scoring entries. A guest continuing the campaign can lose that tie-break as well.

## Root cause
mods/coop/rivals_logic.h:1527-1572 ranks equal scores by core completion and stage wins using explicit counters
with recent-history fallback. mods/coop/wire/rivals.h:233-244,316-320,402-414,543-563 transmits totals and a
bounded history without either explicit tie-break field. The guest applies this at rivals.cpp:1592-1597 and F9
derives stars or tie labels at 2848-2863. The guest handoff at 2339-2344 can save only the counters it has.

## Fix
Added an optional backward-compatible trailer to `wire::rivals::Snapshot` (`mods/coop/wire/rivals.h`) and unified Chronicle tie-break derivation across scoreboard, snapshot, persistence, and Guest Continue (`mods/coop/rivals_logic.h`, `mods/coop/rivals.cpp`; rebased `session` wire lock in `mods/coop/net/messages.lock`):

- Appended a versioned trailer (`magic 0x5256`, `ext_ver 1`, flag 1 `kSnapExtChronicleTieBreak`: `4 x u16 chronicle_stage_wins` + `u8 chronicle_core_mask`) strictly after `chronicle_history` while keeping `kWireVersion = 1` and the v1 prefix byte-identical so `<= 0.8.15` v1 readers decode cleanly and stop before the trailer.
- Updated `Snapshot::apply_to()` to overwrite all 4 slots unconditionally (including explicit zeros) when the trailer is present so slot departure and reuse never leak stale tie-breaks; legacy v1 snapshots without the trailer clear stale guest counters and rebuild from v1 `chronicle_history`.
- Added `Chronicle::effective_stage_wins()` and `Chronicle::effective_core_finisher()` in `mods/coop/rivals_logic.h` and routed `leader_id()`, `Snapshot::from_state()`, `sync_persisted_from_state()`, `persist_slot_before_leave()`, and `export_handoff_blob()` through them.
- Extracted `sanitize_snapshot_for_peer()` in `mods/coop/rivals.cpp` so per-recipient economy and protection-timer masking stays preserved alongside authoritative Chronicle tie-break fields.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan exercising production `wire/rivals.h`, `rivals_logic.h`, and `rivals.cpp` (`tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`, `tests/wire_golden_tests.cpp`, `tests/wire_tests.cpp`); live Wine lab (`rivals_history`, `rivals_midgame_history`) deferred to integration pass.
switch: rivals.core (existing master Rivals switch governs Rivals snapshots and Chronicle; no separate tie-break trailer switch needed)
- Pre-fix FAIL (`build/host/asan-ubsan/rivals_tests` `test_bug2197_chronicle_tiebreak_replication`): 12 failed (`1618 passed, 12 failed`): at 260:260 and across 31/32/33-row eviction boundaries the guest returned tie (`255`) with `stage_wins[0] = 0`, Guest Continue dropped the evicted stage win, evicted Galaxy Core finisher was lost on the guest, and stale guest slot counters were not cleared.
- Post-fix PASS (`66090de6`, ASan+UBSan): `rivals_tests: 1655 passed, 0 failed` (final gate `1697 passed, 0 failed`), `rivals_equivalence_tests: 910 passed, 0 failed`, `wire_golden_tests: 216 golden vectors, 6868 checks passed` (v1 golden unchanged + new `rivals::Snapshot(tiebreak)` vector), `wire_tests: 156 message kinds, ALL OK`, and `validate_tests` all pass, covering 31/32/33/35-row eviction, 260:260 host/guest/promoted-guest agreement, evicted Galaxy Core, slot reuse explicit zeros, per-recipient visibility masking, v1 compatibility, and malformed trailer rejection.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in `66090de6` on `fix/l6-race`; verified pre-fix FAIL (12 failed) -> post-fix PASS in `tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`, `tests/wire_golden_tests.cpp`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
