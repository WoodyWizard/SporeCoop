---
id: BUG-1745
title: "Creations / Species / Captain / Library: Unpaced Reliable Join & Relay Bursts, g_design_sent 5 s Re-Blast Storm, Main-Thread DBPF Scan Hitch, and Unbounded Peer-Hash Maps"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1654, BUG-1704
---

## Report
Independent source verification confirmed 4 exact siblings of `BUG-1704` (which paced only `creations::world_species_out`) across the creation-sync pipeline:
1. **[HIGH] `mods/coop/species_line.cpp:484-520, 621-641, 696-700` (`CN-05`, merges `C3-2`):**
   - `species_line::on_player_join(id)` (L621-641) loops over every other player's `row.tribe`, `row.civ`, and up to `kMaxDesigns` vehicle/building/UFO design bundles, calling `send_bundle()` synchronously in a single frame alongside `world::share_now()` with zero `pending_to(id)` check.
   - `own_tick()` (L484-520) on a guest blasts all local outfit and design bundles synchronously in one frame upon joining/reconnecting.
   - `take_bundle()` (L696-700) on Host immediately relays each received bundle synchronously to all other guests without pacing or checking `pending_to(peer)`.
2. **[HIGH] `mods/coop/creations.cpp:2547-2579, 2666-2685, 3208, 3243, 3262-3299, 4585-4605` (`CN-06`, merges `C3-1`):**
   - **Dead dedup & 5 s WAN re-blast storm (`g_design_sent`):** `serve_design()` (L3274, L3294) inserts `{kind, inst}` into `g_design_sent[guest]`, but `g_design_sent` is NEVER read anywhere in `creations.cpp`. Because the guest's `host_design()` (L3243) re-sends `kAskDesign` every `5.0 s` until the bundle arrives, any congested WAN transfer taking >5 s makes Host re-read disk, re-pack, and re-queue every pending design bundle into `rel_out_` every 5 s with zero dedup and zero `pending_to()` check until `net.queue_cap` kicks the guest.
   - **`serve_species()` unpaced world-DB bypass (L2666-2685):** When `!in_my_creations(k)`, `serve_species()` neither checks nor records `g_own_sent[guest]` and calls `send_bundle()` synchronously on every `kAskSpecies`.
   - **Unpaced `creations::on_player_join()` & host relay bursts (L4585-4587, L4592-4605):** `on_player_join()` synchronously blasts every stored bundle in `g_store` (each up to 4 MB) on the join frame with no `pending_to(id)` check; host bundle relay at L4585-4587 is likewise unpaced.
   - **Main-thread 64 MB DBPF scan hitch (L2547-2579):** Every incoming 18-byte `kAskSpecies` / `kAskDesign` / `kKindPeerSpeciesAsk` calls `records_from_game()`, which synchronously opens and parses up to a 64 MB DBPF on the main game thread with no per-peer rate limit or negative-lookup cache.
3. **[HIGH] `mods/coop/creations_captain.cpp:888-898` (`C3-3`):** Called directly from `creations::on_player_join(id)` (`creations.cpp:4603`), `captain_join(id)` synchronously loops over all stored captain bundles in `g_cap_store` (creature + outfit + captain gear) and calls `send_bundle()` in the same join frame with zero `pending_to(id)` check, compounding `CN-05` and `CN-06`.
4. **[HIGH] `mods/coop/creations_library.cpp:922-932, 948-955, 1022-1039` (`CN-07`):**
   - On `kListHave` (L948-955) and `kKindLibPng` (L1022-1023), Host inserts into `g_peer_have[from]` and `g_session_origin_own[hash]` with NO size cap, allowing unbounded host memory growth over a session.
   - On `kKindLibPng` when `!should_want` (`g_allow_foreign == false`, L1025-1039, added by `BUG-1654`), Host synchronously loops over all waiting peers in `g_pending_wants[h]` calling `send_lib_payload()` immediately instead of using `enqueue_send()` (unlike the `should_want == true` branch at L1053).
   - `library_tick()` (L922-932) sends 1 PNG every `kSendPaceSec` without checking `C.sess->pending_to(pw.peer)` (or active world share backlog), piling PNGs onto an already congested WAN link.

## Root cause
`BUG-1704` paced only `creations::world_species_out()`, leaving the other join, relay, design-ask, captain, and library send loops synchronously dumping multi-chunk reliable bundles straight into `Connection::rel_out_` without congestion-window checks, while `g_design_sent` was written without ever being consulted and `creations_library` omitted map bounds.

## Fix
- Route outgoing join/relay/on-demand bundles in `species_line.cpp`, `creations.cpp`, and `creations_captain.cpp` through per-peer FIFO send queues drained in `tick()` gated on `C.sess->pending_to(peer) < share_logic::species_pace_window(rtt)` (matching `BUG-1704`, preserving bundle-before-row order in `species_line.cpp`).
- In `creations.cpp`: actually consult `g_design_sent[guest]` (with a sensible resend cooldown, e.g. 25-30 s, and cleared on peer leave/rejoin) so `kAskDesign` retries cannot re-blast in-flight bundles; apply equivalent cooldown/dedup to `serve_species()`; add a small per-peer rate limit and short negative-lookup cache around `records_from_game()` so repeated asks cannot stall the main thread.
- In `creations_library.cpp`: cap `g_peer_have[from]` (e.g. `<= 4096`) and `g_session_origin_own` (e.g. `<= 16384`); queue pass-through foreign PNG relays into a bounded paced send queue; gate `library_tick()` sends on `C.sess->pending_to(pw.peer) < kLibQueueBudget`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` verifying `g_design_sent` deduplication/cooldown, paced queue peak `pending_to()` on WAN join bursts across `creations`, `species_line`, and `creations_captain`, and `g_peer_have`/`g_session_origin_own` caps + foreign PNG pacing.
- Live SPORE-lab tests: `creations_rejoin`, `old_species`, `rivals_civ`, `rivals_space`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
