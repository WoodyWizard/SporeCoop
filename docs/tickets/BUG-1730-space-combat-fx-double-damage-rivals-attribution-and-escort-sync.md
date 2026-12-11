---
id: BUG-1730
title: "Space Combat & Squadron: partner weapon FX deferred double-damage/stuck beams, Rivals wrong player_pol attribution, escort ensure_model/kPol & LiveRef ABA"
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
related: BUG-1645, BUG-1668, BUG-1674, BUG-1695
---

## Report
Four verified Space combat, weapon FX, and escort mirror bugs:
1. **[CRITICAL - REPLAYED PARTNER WEAPON FX DEFERRED DAMAGE, 2x LOOP, STUCK BEAMS & RELIABLE FLOOD] `mods/coop/squadron.cpp:397-481, 575-590, 2028-2058`, `mods/coop/spacecoop.cpp:5894-5907`, `mods/coop/space_logic.h:665-688` (`SP-A01`):** `replay_player_fx` holds `g_replaying_player_fx` only across `o_FireTool`, which clears microseconds later while the spawned projectile/bomb/AoE/beam flies and hits targets on later frames. Neither `squadron.cpp:h_TakeDamage` nor `spacecoop.cpp:h_WorldTakeDamage` suppresses hits whose attacker is a partner puppet (`C.puppet_owner(att) >= 0`), causing 2x damage on Host (`MSG_UFO_HIT` + puppet hit), planetary `WC_DAMAGE` amplification loops, and friendly/neutral NPC damage. Continuous/beam tools in `g_fx_tools` never receive `OnMouseUp`, leaving beams stuck firing; `WC_PLAYER_FX` also floods reliable `MSG_SPACE` at up to 15.4 Hz per player.
2. **[HIGH - SPACE RIVALS WRONG ATTACKER ATTRIBUTION] `mods/coop/spacecoop.cpp:4214, 4236`, `mods/coop/squadron.cpp:1788` (`SP-A16`):** `WC_DAMAGE`, `WC_DESTROY_CITY`, and `squadron::apply_hit` attribute remote players' attacks on NPCs to `player_pol()` (the receiver's own empire). In Space Rivals, Rival A attacking an NPC while Player B is present causes Spore to blame Player B, triggering hostile relation drops and NPC wars against the innocent player (and self-pol suppression when Rival A attacks Player B's colony).
3. **[HIGH - `EscortMirror` RAW `void*` ABA WITHOUT `LiveRef`] `mods/coop/squadron.cpp:1554-1612, 1680-1712` (`C4-1`):** `EscortMirror` stores raw `void* u` without `game::LiveRef` (and `g_own_escort_id` keys by raw `void*`). If a mirrored escort despawns and Spore allocates an unrelated NPC UFO at the same heap address, `live(em.u)` returns true and `escort_tick` teleports, pins, zeroes velocity, and sets `Invincible = 1` on the unrelated NPC ship.
4. **[MEDIUM - ESCORT MIRRORS SKIP `ensure_model`/`host_design` & STALE `kPol`] `mods/coop/squadron.cpp:1600-1610, 1690-1713` (`SP-A21`):** `on_escort_state` checks `creations::key_known` only (bypassing `host_design` and `ensure_model`, risking wrong ship or `SetVisible` crash on missing parts) and stamps `epol` only at spawn without updating `kPol` on mid-system Neutral <-> War transitions in Space Rivals.

## Root cause
Short-lived synchronous callguard around asynchronous projectiles, Together-only `player_pol()` assumption in damage replay, and raw pointer/incomplete setup in `BUG-1645` escort mirrors.

## Fix
- Drop all hits in `squadron::h_TakeDamage` and `spacecoop::h_WorldTakeDamage` whose resolved attacker is a partner or retired puppet (`C.puppet_owner(att) >= 0 || modes::space_retired(att)`), suppress null-attacker AoE damage during active replayed AoE windows, track active beam tools per `(origin, tool_inst)` to call `OnMouseUp` after ~0.3s idle, and move `WC_PLAYER_FX` to unreliable delivery.
- In Space Rivals, resolve sender's local rival mirror political ID (`spaceallies::mirror_pol_of(origin)`) or `0xFFFFFFFFu` instead of `player_pol()`.
- Replace raw `void* u` in `EscortMirror` with `game::LiveRef` (key `g_own_escort_id` by `object_serial`), run `creations::ensure_model` + `host_design` before `a_SpawnUFO`, and refresh `F<uint32_t>(em.u, kPol)` in `escort_tick` when `war_with(origin)` changes.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests in `tests/space_tests.cpp` and `tests/space_rivals_tests.cpp`.
- Live SPORE-lab `space`, `rivals_space`, and `space_fleet_leader` runs verifying single-applied weapon damage, clean beam shutoff, and zero false NPC aggro in Rivals.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
