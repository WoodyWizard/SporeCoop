---
id: BUG-1704
title: "Space Reconnect Reliable Queue Flood in creations::world_species_out (11.2 MB Burst, 31.6% Loss, World Stall & Session-Report Timeout)"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Discord #bug-reports (thread Coop bugs/crashes, randomhulyegyerek, v0.8.7.1, report-20261210-165300.txt & session-report-20261210-165500.zip)
role: host
versions: 0.8.7.1
fixed_in: 0.8.7.2
branch: main
commits: 0e4cbcc7
tests: tests/core_tests.cpp, tools/tests/coop_creations_rejoin.py, tools/tests/coop_old_species.py
switch: creations.pace_world_species
signature:
docs:
related: BUG-0200, BUG-1108, BUG-1434
---

## Report
In Space Rivals on v0.8.7.1 (Host `M0ng0r`, Guest `Zadla`), when `Zadla` reconnected at `16:52:40`, `creations::world_species_out` synchronously packed and queued 124 species bundles (79 `own creation` + 45 `world species`, ~11 MB total, >10,000 reliable chunks) in 60 ms (`16:52:43.518..16:52:43.570`) right before a 20.2 MB Space world share (`13 files, 20245595 bytes`).
On a ~150-190 KB/s WAN link, the host's reliable backlog exploded to `queue_peak = 11,240,946 bytes` (70% of the 16 MB `net.queue_cap` kick limit), `pending = 10050`, `loss = 31.6%`, `rtt = 977 ms`, the world transfer stalled at `file 0/13`, and `SporeCoop-session-report-20261210-165500.zip` timed out waiting for `Zadla`.

## Root cause
`world::share_now()` invokes `g_share_hook(peer, fs)` -> `creations::world_species_out(peer, files)` synchronously before the world transfer starts. While `world::tick()` strictly paces its own file chunks to `s.pending_to(peer) < window` (`window = 600` on LAN `rtt < 40 ms`, `160` on WAN), `creations::world_species_out()` looped over all species keys found in the 20 MB Space save and called `send_bundle()` synchronously for every single one with zero congestion control or per-frame budget. That dumped >10,000 reliable packets directly into `Connection::rel_out_`, causing `Connection::build_packet()` to blast up to `kRelWindow = 2048` packets onto the WAN link at once, overflowing router buffers and starving the world transfer.

## Fix
1. Add a pure testable pacing helper (`creations_pace_logic` / `mods/coop/share_logic.h`) computing the congestion window (`600` for LAN `0 <= rtt < 40 ms`, `160` for WAN) and per-tick bundle budget (`8`), matching `world.cpp`'s flow control.
2. In `mods/coop/creations.cpp` (switch `creations.pace_world_species`, default on):
   - Replace the synchronous 124-bundle burst in `world_species_out(peer, files)` with a deduplicated per-peer queue (`g_world_species_q[peer]`) drained smoothly in `creations::tick()` while `C.sess->pending_to(peer) < window` (and up to 8 bundles per tick so disk reads do not hitch the main thread).
   - Clear a peer's pending species queue on `on_player_join(id)`, `on_player_leave(id)`, `on_session_end()`, and when the peer disappears from `C.sess->players()`.
   - Expose `creations::world_species_busy(uint8_t peer)` so `world::tick()` still sends `MSG_WORLD_OFFER` immediately (so the guest sees transfer progress right away) and yields `MSG_WORLD_FILE` / `MSG_WORLD_CHUNK` / `MSG_WORLD_DONE` until the peer's paced species queue drains, preserving strict ordering ahead of `MSG_WORLD_DONE` and guest world load while keeping reliable backlog bounded to ~160-240 packets on WAN instead of >10,000.

3. Also fixed `collect_species_bundle` in `mods/coop/creations.cpp` (caught by live `old_species` lab verification): when a replaced player creation's package was unregistered but a stray cached `creaturedata` record still answered `records_from_game`, `collect_species_bundle` skipped merging `g_old_recs` and sent a broken 1-record bundle without its `crt`/`bem` model; it now merges `g_old_recs` whenever either the model or `creaturedata` record is missing.

## Verification
- no-fail-run: pacing flow-control window (`species_pace_window` / `species_can_send_more`) verified via unit simulation of 124 x 80-chunk bundles on WAN (peak pending <= 240 vs >10,000 before) and live multi-instance `SPORE-lab` creation/rejoin tests.
- PASS: `tests/core_tests.cpp` (`BUG-1704` pacing tests under ASan/UBSan).
- PASS: `creations_rejoin` (lane 2, run `20261210-103058`), `old_species` (lane 4, run `20261210-103358`), `rivals_space`, `space_rivals_rejoin_jump`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Discord reports `report-20261210-165300.txt` and `SporeCoop-session-report-20261210-165500.zip` on v0.8.7.1.
- 2026-12-10: fixed and verified via `core_tests` and live `SPORE-lab` (`creations_rejoin`, `old_species`, `rivals_space`, `space_rivals_rejoin_jump`); released in 0.8.7.2.
