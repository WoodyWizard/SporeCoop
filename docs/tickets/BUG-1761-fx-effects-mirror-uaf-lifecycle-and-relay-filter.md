---
id: BUG-1761
title: "Effects & Mirror FX: Fix UAF in effects::watch() and Stale g_q Pointers, Filter Foreign FX Before Host Relay, and Reset g_last_rx_from / g_rx_stops"
status: fixed
kind: crash
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0422, BUG-0451, BUG-1049, BUG-1243, BUG-1252, BUG-1266, BUG-1516, BUG-1699
---

## Report
Source verification of `mods/coop/effects.cpp` and `mods/coop/mirror_fx.cpp` confirmed 3 effect lifetime, UAF, and relay-filtering bugs:
1. **[HIGH - `UI-03`] Use-after-free in `effects::watch()` on raw unretained `g_watch_own` / `g_watch_rx`, plus stale raw pointers in `g_q` across session/world teardown (`mods/coop/effects.cpp:421-472, 720-723, 995-1003, 1222-1225, 1325-1344, 1452-1476`):**
   - `process_world()` (`721`) and `on_message()` (`1223`) store raw un-AddRef'd `void* fx` into `g_watch_own` / `g_watch_rx`. Neither `on_session_end()` (`1325-1344`) nor `live_tick()` clears them when effects expire or worlds tear down.
   - `effects::watch()` (`1459-1467`) checks only `now() - at <= 30.0` and `skg::readable(fx + 0x9C, 0x38)` before performing a virtual call `game::effect_active(fx)`, risking a UAF vtable crash on freed/reused memory.
   - `g_q[256]` (`430-462`) queues raw `void* fx` and `void* creature` pointers from hooks and is not drained/discarded on `on_session_end()` or mode/world transitions before `tick()` (`995-1003`) processes them.
2. **[MEDIUM - `UI-15`] `effects.cpp`: `PLAYER_STATE` omits `g_last_rx_from` (re-inserting departed player in `status()`), and host relays filtered/foreign `MSG_EFFECT` IDs before local checks (`mods/coop/effects.cpp:188-189, 1097-1142, 1584-1586`):**
   - `PLAYER_STATE("effects", ...)` (`188-189`) erases `id` from `g_last_rx` without resetting `g_last_rx_from`; `effects::status()` (`1584-1586`) then runs `g_last_rx[g_last_rx_from]`, re-inserting a default entry for the departed player.
   - `on_message()` (`1097-1142`) relays incoming guest `MSG_EFFECT` via `broadcast_reliable` at line `1108` BEFORE checking `own_only(id)` (`1123`), `space_loop_blocked(id)` (`1127`), `0xDB6F2233u` Tribe Rivals baby FX (`1131`), `held_id(id)` (`1133`), and `foreign_id(id)` (`1137`), forwarding known skin-painter `foreign_id` effects to other guests where they fault `StartRender`.
3. **[LOW - `UI-17`] `mirror_fx.cpp`: `g_rx_stops` never resets across sessions/worlds, and rate-limited starts still mutate `g_keys` / `g_sent_keys` (`mods/coop/mirror_fx.cpp:109, 152-153, 217-220, 293-294`; `mods/coop/effects.cpp:636-658`):**
   - `LIFECYCLE_STATE("mirror_fx.keys", ...)` (`152`) never clears `g_rx_stops`, saturating its 512-entry cap (`293`) across warm sessions.
   - Both `mirror_fx.cpp:217-220` (`key_start()` before `send_effect()` -> `take_token()`) and `effects.cpp:636-658` (`g_sent_keys` mutated before `take_token()`) record and even evict/stop active keys for starts that are immediately dropped by rate limiting.

## Root cause
Effect diagnostic caches and ring buffers lacked world/session invalidation, and host relay ran ahead of effect blocklists and rate-limit token checks.

## Fix
1. Snapshot `watch()` fields by value when effects are created/received (or clear `g_watch_own`/`g_watch_rx` on world/session change and `live_tick` release instead of calling `effect_active` on raw pointers), and clear `g_q` in `on_session_end()` and on mode/world transitions.
2. Reset `if (g_last_rx_from == id) g_last_rx_from = 0xFF;` inside `PLAYER_STATE("effects", ...)` and use `g_last_rx.find(g_last_rx_from)` in `status()`; move the `own_only`, `space_loop_blocked`, `0xDB6F2233u`, `held_id`, and `foreign_id` checks ahead of the host relay at line `1097`.
3. Clear `g_rx_stops` in `LIFECYCLE_STATE("mirror_fx.keys", ...)`, and check `take_token()` before mutating `g_keys` / `g_sent_keys` for non-stop starts.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests covering `PLAYER_STATE` cleanup + `effects::status()`, host relay filtering of `foreign_id`/`own_only`, `g_rx_stops` reset, and rate-limited start non-mutation.
- Run `make -j$(nproc) all && make -j$(nproc) test` and Creature/Tribe/Cell effect relay lab tests.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
