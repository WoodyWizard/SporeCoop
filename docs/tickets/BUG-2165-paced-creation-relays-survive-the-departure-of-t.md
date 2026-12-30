---
id: BUG-2165
title: Paced creation relays survive the departure of their owner
status: fixed
kind: desync
stage: All
reported: 2026-12-29
source: Local review of creation relay queues
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-replay
commits: dfe94aea
tests: tests/species_tests.cpp (BUG-2165: paced creation relays pruned across destinations on owner departure)
signature:
docs:
related: BUG-0076, BUG-1745
---

## Report
A guest's creature selection can still be delivered to another guest after the sender leaves. A replacement taking that player ID can be associated with the previous selection until its own appearance arrives. The stale relay also runs when the slot remains vacant.

## Root cause
creations.cpp:5759-5765 stores a player's bundle and enqueues it per recipient. Pacing can leave the bundle in g_bundle_out_q[observer] until that recipient's reliable backlog falls (3132-3149, 3180-3214, 5553-5554). The leave handler removes stored, applied and in-progress data by owner, but removes outgoing queues only by destination (5790-5823). The join handler at 5769-5785 also clears only the newcomer's destination queue. The old data can therefore be sent after the reliable leave and join notifications. The guest dispatches the old owner ID through the player apply queue (4080-4171).

## Fix
Added portable paced relay queue helpers (`creations::is_player_owned_relay_kind`, `creations::enqueue_paced_bundle_entry`, `creations::prune_paced_bundle_queue_for_player`, and `creations::prune_paced_bundle_queue_absent`) in `mods/coop/creations.h` and wired `mods/coop/creations.cpp` so `on_player_leave`, `on_player_join`, and `drain_bundle_out_q` (under existing `core.creations_leave`) remove destination queues as before and also filter every remaining destination's queued player-owned relays (`kCreature`, `kCell`, `kUfo`, `kKindCaptain`, `kKindLineageCell`) for the departing owner. Host design kinds (`kOwnDesign`, where `owner` denotes `ModelKind`), world/peer species (`kWorldSpecies`, `kOwnSpecies`, `kKindHostProps`, `kKindPeerSpecies`), unrelated owners, and same-owner coalescing are preserved.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan against unmodified vs fixed production `mods/coop/creations.cpp` plus `build/host/asan-ubsan/species_tests`; live Wine lab (`space_host_ship_design`) queued for integration pass.
switch: core.creations_leave (existing BUG-0076 leave-cleanup switch gates owner-relay pruning in `on_player_leave`, `on_player_join`, and `drain_bundle_out_q`)
- Pre-fix FAIL (ASan+UBSan native repro against unmodified `mods/coop/creations.cpp`): at 160 pending messages to observer 2, both `replace_before_drain` (`FAIL replace_before_drain: expected late=0 model=0, got late=1 model=111`) and `vacant_before_drain` (`FAIL vacant_before_drain: expected late=0 model=0, got late=1 model=111`) delivered A's stale creation 111 after A departed.
- Post-fix PASS (`dfe94aea`, ASan+UBSan native check against updated `mods/coop/creations.cpp` plus `build/host/asan-ubsan/species_tests`): all 5 production-code modes passed (`control_early_159`: `late=0, model=0`; `replace_before_drain`: `late=0, model=0`; `vacant_before_drain`: `late=0, model=0`; `replace_with_fresh_222`: `late=1, model=222`; `observer_left`: `late=0, model=0`), and `species_tests` verified 3-player source departure filtering across multiple observers, preservation of `kOwnDesign` entries for `owner=1..3` (`ModelKind`), preservation of `kWorldSpecies`/`kOwnSpecies`/`kKindHostProps`/`kKindPeerSpecies` and unrelated owners, separate destination removal, drain-time absent-owner filtering, and same-owner coalescing (`222 -> 223`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, `python3 tools/refactor_oracle.py --verify`, and `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp --forbid creations.cpp:species_line.cpp` (`creations.cpp -> species_line.cpp: absent`).

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-30: Fixed on `fix/l5b-replay` (`dfe94aea`) and verified with ASan+UBSan `species_tests`, direct `creations.cpp` execution, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
