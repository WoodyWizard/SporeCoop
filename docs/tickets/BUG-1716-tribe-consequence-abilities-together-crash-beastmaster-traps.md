---
id: BUG-1716
title: "Tribe Consequence Abilities: Together tribe+0x11C NULL-deref crash, permanent Beastmaster animals, ghost trap lockout, and Flying Fish premature/XY spawn"
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe
switch:
signature:
docs:
related: BUG-1643, BUG-1661, BUG-1683, BUG-1698, BUG-1699, BUG-1700
---

## Report
1. **[CRITICAL - HOST CRASH] `TRIBE-01` (`mods/coop/tribe.cpp:5023-5072, 1070-1119`):** In Together mode (`!rivals_on`), `host_consequence_ability` temporarily writes `F<void*>(target_tribe, 0x11C) = chief` (`:5024`, unguarded against SEH) so `a_AbilityUse` (`0x00D1E930`) queues `ab_idx = species_count + 1 + slot`, then immediately restores Host's chieftain at `:5072`. On subsequent frames, `h_BTTick` never swaps `tribe+0x11C` or hooks `Citizen_IsLeader` (`0x00C23430`). Verified via `objdump`: `Citizen_IsLeader` compares `[tribe+0x11C] == this` (returning `false` for Guest's co-chieftain), causing `Citizen_GetAbility` (`0x00C24E40` -> `0x00C24E95`) to jump to `0x00C24EB8` and return `nullptr` for consequence slots. `BT_FlyingFish` (`0x00DB33AE`) immediately executes `mov eax, DWORD PTR [edi+0x130]` (`0x00DB33BC`) with no null check -> immediate Host crash (`0x00000130`). `BT_Beastmaster` (`0x00DB9449`) likewise crashes on NULL; `BT_Fireworks`/`BT_Storm`/`BT_Traps`/`BT_FireBombs` silently abort.
2. **[CRITICAL - PERMANENT ENCHANT / CAP BYPASS] `TRIBE-02` (`mods/coop/tribe.cpp:743, 873-933`, `h_BTBeastmaster`):** In Tribe Rivals, `h_BTBeastmaster` removes Guest's newly enchanted animals from `cTribeUI+0x94`, stores `LiveRef`s in `g_beastmaster[owner]`, and restores Host's vector/timer (without SEH protection). `g_beastmaster` is never ticked or read anywhere. Verified via `objdump` on `cTribeUI::Update` (`0x00CDF840..0x00CDF8DF`): native expiry only un-enchants animals in `cTribeUI+0x94`. Guest's enchanted animals stay enchanted permanently and bypass `BT_Beastmaster`'s native 4-animal cap (`0x00DB9523`), allowing an unlimited permanent army.
3. **[HIGH - GHOST TRAPS / LOCKOUT / ABA] `TRIBE-05` (`mods/coop/tribe.cpp:816-834, 7026-7114`):** `h_TribeTrapTrigger` returns early on Guests (`:819`), `traps_host_tick` returns early when `positions.empty()` (`:7042`) so the final despawn is never sent, and `flush_guest_traps_task` (`:7066-7091`) only creates missing proxies and never destroys proxies absent from `want`. Every trap remains permanently on Guests as a ghost until `g_guest_trap_proxies.size() >= 24` (`:7080`) locks out all future traps. Additionally, `h_TribeTrapTrigger` (`:823-828`) does not verify `it->second.trap_serial == game::object_serial(trap)` (raw `void*` ABA) and erases `it` before `o_TribeTrapTrigger` completes.
4. **[HIGH - DOUBLE/PHANTOM FISH / WRONG COORDS] `TRIBE-09` (`mods/coop/tribe.cpp:936-959, 6988-7024`):** Verified via `objdump` on `BT_FlyingFish` (`0x00DB3360..0x00DB3395`): `state[1]` has 10 states (`0..9`), and only state `3` (`0x00DB3625`) spawns Swarm effect `0x3F370771`. `h_BTFlyingFish` (`:936-953`) triggers on state `0`, causing double spawns (8 bundles) when walk+windup exceeds 2.5 s and 4 phantom bundles on cancelled casts. `note_host_flying_fish_drop()` (`:955-959`) marks ALL entries `spawned = true`, cancelling rival Guests' concurrent off-camera casts. `flying_fish_host_tick` (`:7011`) adds offsets in raw world XY without planet surface tangent projection or `game::ground_radius(bp)`, spawning fish buried underground or floating in midair.

## Root cause
Post-cast simulation lifetimes of Tribe consequence abilities (`tribe+0x11C`, `g_beastmaster`, trap proxies, `BT_FlyingFish` state machine) were only hooked at cast time or partially replicated.

## Fix
- Wrap `target_tribe+0x11C` in `host_consequence_ability` with `ScopedTribePtr` (`game::swap_open`) and either hook `Citizen_IsLeader` (`0x00C23430`) or temporarily swap `target_tribe+0x11C` inside `h_BTTick` whenever `self` matches an active Together `g_cons_active[p].chief` (`LiveRef`-verified).
- Add `beastmaster_host_tick(double now)` replicating `cTribeUI::Update` (`0x00CDF840..0x00CDF8C1`) expiry cleanup when `now >= expires_at` or chief dies; enforce the 4-animal cap per `owner`; wrap `ui+0x94`/`+0x1A0` swap in an RAII/lend-ledger guard.
- Send `n = 0` once when `traps_host_tick` transitions from non-empty to empty; destroy unmatched proxies in `flush_guest_traps_task`; verify `trap_serial` in `h_TribeTrapTrigger` and erase only after `o_TribeTrapTrigger`.
- Gate `h_BTFlyingFish` tracking on `state[1] == 3`; match `note_host_flying_fish_drop(pos)` to the nearest entry within 25 m; project the 4 bundle offsets onto an orthonormal tangent basis around `normalize(it->pos)` and `game::ground_radius(bp)`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe (20261210-200837), 0 faults).
- Unit tests in `tests/tribe_tests.cpp` and `tests/tribe_rivals_tests.cpp`.
- SPORE-lab: `tribe`, `rivals_tribe` (casting all 6 consequence abilities as Guest in both Together and Rivals).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
