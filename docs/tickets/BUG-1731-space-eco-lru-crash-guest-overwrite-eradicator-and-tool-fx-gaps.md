---
id: BUG-1731
title: "Space Eco, Tools & Tutorial: g_kept/g_kept_t LRU end() crash, Guest entry_sync_tick overwrite, off-planet Eradicator, K_TOOL_FX opcodes/null listener/Buster queue, Host tutorial sync"
status: fixed
kind: crash
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1648, BUG-1665, BUG-1669, BUG-1695
---

## Report
Five verified Space ecosystem, tool-FX, and tutorial-sync bugs:
1. **[CRITICAL - `g_kept`/`g_kept_t` DESYNC `end()` DEREF CRASH] `mods/coop/space_eco.cpp:524-529, 1429-1430` (`SP-A02`):** `sync_eco_active_planet_now()` writes `spaceeco::g_kept[pid] = m;` directly without updating `g_kept_t` (unlike `keep(m)`). After visiting >64 planets, `keep()`'s `while (g_kept.size() > kKeptMax)` loop empties `g_kept_t`, `std::min_element` returns `g_kept_t.end()`, and `old->first` dereferences the sentinel -> crash.
2. **[HIGH - GUEST `entry_sync_tick` OVERWRITES HOST ECOSYSTEM ON EVERY LANDING] `mods/coop/space_eco.cpp:520, 1074-1089` (`SP-A05`):** `keep()` returns immediately on Guests (`!is_host()`), so `g_kept` is always empty on Guests. `entry_sync_tick()` (`line 1078`) gates Guest broadcast on `!g_kept.count(pid)`, causing Guests to broadcast stale local `cPlanetRecord` ecosystems on every landing and overwrite Host's authoritative `g_kept[pid]`.
3. **[HIGH - BIDIRECTIONAL SPACE TUTORIAL SYNC DEAD CODE ON HOST] `mods/coop/spacecoop.cpp:2191, 3904-3908`, `mods/coop/space_logic.h:438` (`SP-A04`):** `BUG-1648` let Guests send `K_MISSION` tutorial flags to Host, but `tut_sync_apply_guest()` passes `spaceext::is_host()` into `spacelogic::tutorial_sync_decide(...)`, which immediately returns `{}` at `space_logic.h:438` whenever `is_host == true`.
4. **[HIGH - `K_TOOL_FX` 4 UNHANDLED OPCODES, UNSENT BEAM_DOWN, NULL `g_tool_listener` & UNQUEUED OFF-PLANET BUSTER] `mods/coop/spacecoop.cpp:2872-2886, 3044, 3121, 3140, 3399, 3505, 4107-4111, 4300-4455` (`SP-A17`):**
   - `TFX_DROP_CARGO (5)`, `TFX_STATIC_CLING (8)`, `TFX_CROP_CIRCLE (11)`, and `TFX_STORE_TRADE (13)` are sent by hooks but have zero receiver branches in `K_TOOL_FX`; `TFX_BEAM_DOWN (12)` has a receiver branch but is never sent.
   - `g_tool_listener` is captured lazily on first local `h_ToolMsg`, so partners who have not used a tool silently drop `PO_TERRAIN_STAMP`, `PO_SANCTUARY`, `SW_BUSTER_DET`/`FIN` (on-planet), and `TFX_SUPERSIZER`.
   - Off-planet `SW_BUSTER_FIN` (`4107-4111`) drops planet destruction if the star's planets are not yet generated or receiver is in an Editor.
5. **[MEDIUM - OFF-PLANET SPECIES ERADICATOR FAILS IN RIVALS/PROTECTED HOMEWORLDS] `mods/coop/space_eco.cpp:820-833, 943-958` (`SP-A24`):** `K_ECO_MUTATE` is dropped off-planet (`line 949`), and the follow-up `K_ECO` sets `preserve_local = true` in Space Rivals / protected homeworlds, merging instead of removing the eradicated species.

## Root cause
Bypassing `keep()` in `sync_eco_active_planet_now`, relying on Host-only `g_kept` on Guests, leftover `is_host` short-circuit in `tutorial_sync_decide`, and incomplete receiver wiring/queueing for tool FX and off-planet eco mutations.

## Fix
- Call `spaceeco::keep(m)` in `sync_eco_active_planet_now()` and guard `if (g_kept_t.empty()) { g_kept.erase(g_kept.begin()); continue; }` in `keep()`.
- Track Guest-received/synced planets in a per-epoch `g_synced_planets` set and check `!g_synced_planets.count(pid)` after a brief settle window in `entry_sync_tick()`.
- Remove the `is_host` early return from `tutorial_sync_decide` when applying received peer masks in Space Together.
- Implement receiver branches for the 4 sent `ToolFxOp` opcodes (and send/remove `TFX_BEAM_DOWN`), resolve `SpaceToolListener` proactively on Space entry, queue off-planet `SW_BUSTER_FIN` in a bounded `EpochSet`, and queue/apply off-planet `K_ECO_MUTATE` removals.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests in `tests/space_tests.cpp` for `tutorial_sync_decide` with `is_host == true`, LRU eviction invariant, and Guest eco sync set.
- Live SPORE-lab `space` and `rivals_space` runs verifying Guest->Host tutorial progression, eco preservation on landing, and Planet Buster / Eradicator sync.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
