---
id: BUG-2199
title: Paced Space replay can overwrite newer terraforming records and star or planet names
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-replay
commits: 211a43a0
tests: tests/space_tests.cpp (Space paced terraforming and entity-rename replay send-time resolution (BUG-2199))
signature:
docs:
related: BUG-0883, BUG-1155, BUG-1736, BUG-1787, BUG-2143
---

## Report
In Space Together, let a host have five stored terraforming records and five custom names. Start
a catch-up replay to a guest. After the first batch, update a remaining planet and rename a
remaining star. Even with an empty transport backlog and ordered delivery, the guest can end up
with the old atmosphere and receive the old name last. This concerns the Space world replay
queue, separate from the shared city layout queue in BUG-2143.

## Root cause
* `mods/coop/spacecoop.cpp:2517-2529,2545-2561,2593-2606` copies names and planet values into
  per-peer queues. Lines 2608-2663 send up to four of each per tick. The queued values have
  no freshness check against the current cache at send time.
* A live `terra_rec_tick` (`spacecoop_terra.cpp:191-213`) sends the new record and updates the host
  cache. Likewise `spacecoop.cpp:2500-2512,3600-3638` updates a name and broadcasts it. Neither
  replaces an older queued copy. The next replay tick can send that older value last.
* `space_msg_world.cpp:39-46,223-254` processes these as ordinary updates. For a generated planet
  away from the guest, `spacecoop_terra.cpp:353-373,398-416` writes the last values. A stable host
  record does not trigger another live broadcast. Entering the star again may repair the record.

## Fix
Added `spacecoop::PacedWorldReplay` in `mods/coop/space_dispatch_internal.h` and wired `mods/coop/spacecoop.cpp` and `mods/coop/spacecoop_terra.cpp` through `g_paced_world_replay`. Per-peer terraforming and custom-rename queues now store deduplicated keys (`uint32_t` planet ID for terraforming and 64-bit `((is_star << 32) | id)` typed key for renames so equal numeric star and planet IDs stay isolated) and resolve the current retained value from bounded LRU caches (`kTerraKeptCap = 64`, `kCustomRenamesCap = 256`) right before sending, keeping the 4-per-tick pacing limit. Cache eviction explicitly prunes evicted keys from pending peer queues and skips absent keys at drain time so obsolete values cannot be revived, and `sync_epoch` / `clear_all` reset caches and peer queues consistently on world and session resets.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan against unmodified production `mods/coop/spacecoop.cpp` + `mods/coop/spacecoop_terra.cpp` plus `build/host/asan-ubsan/space_tests`; live Wine lab (`space_terra_late`, `space_spice_names`) queued for integration pass.
switch: none (resolving current retained terraforming and rename values at paced send time is an unconditional correctness fix with no legacy toggle needed)
- Pre-fix FAIL (ASan+UBSan native repro against unmodified `mods/coop/spacecoop.cpp` + `mods/coop/spacecoop_terra.cpp`): `drain_before_live` ended at `(0.75, New)`, while `live_before_drain` rolled back to `(0.25, Old)` (`FAIL live_before_drain: expected (0.75, New), got (0.25, Old)`).
- Post-fix PASS (`211a43a0`, `build/host/asan-ubsan/space_tests`): verified both `drain_before_live` and `live_before_drain` end at `(0.75, New)`, superseding both the first and last queued entries across multiple paced batches cannot be rolled back, equal numeric star and planet IDs stay isolated by entity kind, over-256 rename and over-64 terraforming insertions perform deterministic LRU eviction without reviving obsolete values or rolling back live updates, and world epoch resets drop all stale caches and queued replays.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, `python3 tools/refactor_oracle.py --verify`, and `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp --forbid creations.cpp:species_line.cpp`.

## History
- 2026-12-29: Opened after reproducing stale paced world replay against main c4c41e0d.
- 2026-12-30: Fixed on `fix/l5b-replay` (`211a43a0`) and verified with ASan+UBSan `space_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
