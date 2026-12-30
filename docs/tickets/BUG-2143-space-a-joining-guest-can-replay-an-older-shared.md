---
id: BUG-2143
title: Space: a joining guest can replay an older shared city layout after the current one
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-map
commits: feb7a330
tests: tests/space_tests.cpp (Space shared city paced replay resolution & partner isolation (BUG-2143))
signature:
docs:
related: BUG-1647, BUG-1733, BUG-1736, BUG-1787
---

## Report
In Space Together, a guest joining after two edits to a shared colony can end up seeing the earlier building layout. A host and the newly joined guest can then keep different layouts even with ordered, lossless delivery.

## Root cause
On a shared city edit, space_map.cpp:2333-2348 stores the guest's layout by owner and planet and applies it to the host. A later host edit updates the host layout and its broadcast hash, while the old guest copy stays in the partner cache. K_ROSTER_REQ (2296-2316) queues the current host layout first and the cached partner layout second. The receiving guest treats the differing second layout as a fresh shared edit and queues it for application (2384-2400, 632-642). Each planet keeps only the last queued edit. The unchanged hashes suppress subsequent correction (1277-1301).

A second source of stale replay is the copy captured at enqueue time. When the target already has more than 256 reliable messages pending, the paced queue waits (1255-1273) while a newer layout can go through the ordinary broadcast. Draining the queue then sends the old snapshot last.

## Fix
Added `spacelogic::PacedCityReplayQueue` and `spacelogic::resolve_paced_city_ref()` in `mods/coop/space_logic.h` and switched `g_city_send_q` in `mods/coop/space_map.cpp` from storing frozen blob copies to storing deduplicated planet references `(peer, owner, planet, world_epoch, session_gen, shared)`. At drain time, each reference validates session generation, world epoch, target peer presence, and owner presence, skips backpressured peers (`pending_to > 256`) while keeping peer isolation, and resolves one authoritative layout per planet: for a Space Together shared planet, the still-pending unapplied guest edit (if queued for the current epoch) takes priority over the live host colony layout, and stale owner-specific partner cache copies are never kept or replayed for shared planets (cleared on shared `K_COLONY` receipt and on `flush_shared_cities()` completion, and skipped in periodic partner relay and `K_ROSTER_REQ` enqueue). Newer host planner edits (`sync_colony_cities_now(edited_planet)`) supersede pending unapplied guest edits, private/non-shared partner colonies remain isolated under their owner, and `PLAYER_STATE("space_map")` prunes queued references on peer/owner departure.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling unmodified vs fixed production `mods/coop/space_map.cpp` (`city_rejoin` flow) plus `tests/space_tests.cpp` covering `PacedCityReplayQueue`, `resolve_paced_city_ref`, and wire `ColonyPart`; live Wine lab (`space_city_keep`) queued for integration pass.
switch: none (resolving the current authoritative layout at paced send time and deduplicating shared-planet sources is an unconditional correctness fix with no legacy toggle needed)
- Pre-fix FAIL (ASan+UBSan native run against unmodified `mods/coop/space_map.cpp`): `prior_guest` emitted `order=2,1,` leaving `guest=1` while `host=2` (`FAIL prior_guest: expected guest=2 got 1`), and `queued` (backlog 257 -> 0) emitted `order=2,1,` leaving `guest=1` while `host=2`.
- Post-fix PASS (`feb7a330`, ASan+UBSan native run against updated `mods/coop/space_map.cpp` plus `build/host/asan-ubsan/space_tests` and `space_rivals_tests`): live `space_map.cpp` passed all 5 modes (`host_only`: `order=2, guest=2`; `prior_guest_unchanged`: `order=1, guest=1`; `prior_guest`: `after_join=1 order=2, guest=2`; `queued_clear`: `order=2,2, guest=2`; `queued`: `order=2,2, guest=2`), and `space_tests: all passed` / `space_rivals_tests: 801 passed, 0 failed` additionally verified pending unapplied guest edits (host landed or in Editor, including after the editing guest departs), non-shared private partner colonies updated while backpressured, owner departure pruning, adoption of a private colony into shared, peer isolation under backpressure, and epoch/session invalidation.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp` (`net_out_edges=0`, forbidden edge absent), `python3 tools/refactor_oracle.py --verify`, `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, and `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
- 2026-12-30: Fixed on `fix/l5a-map` (`feb7a330`) and verified with ASan+UBSan `space_tests`, `space_rivals_tests`, direct `space_map.cpp` execution, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
