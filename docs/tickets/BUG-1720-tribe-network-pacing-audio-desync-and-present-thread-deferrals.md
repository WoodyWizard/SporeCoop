---
id: BUG-1720
title: "Tribe networking, audio & Present-thread: h_CommunityEditorRotate & social reliable flood, h_ThemeStop/concurrent party audio desync, and SetSpecies/GrowUp/BundleCreate deferrals"
status: fixed
kind: bug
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
related: BUG-1662, BUG-1700, BUG-1704
---

## Report
1. **[MEDIUM - RELIABLE FLOOD] `TRIBE-11` (`mods/coop/tribe.cpp:5449-5477, 6806-6835, 6854-6865`):** Verified via `objdump` on `0x00D12C56` -> `CommunityEditor_Rotate` (`0x00D0C1B0`): it executes on every mouse-move frame while rotating a tool shack in Tribe Planner. `h_CommunityEditorRotate` unconditionally sends reliable `kCmdMoveTool` (Guest->Host) and broadcasts reliable `kAnimToolPose` (Host->all Guests) with zero rate limit or epsilon check (120 upstream / 360 downstream reliable packets in 2 s in 4p). Additionally, `tribe_social_send_for_tribe` (`:5471-5477`) sends periodic 10 Hz `kAnimSocialState` snapshots via `send_reliable_to` instead of unreliable.
2. **[MEDIUM - AUDIO DESYNC] `TRIBE-18` (`mods/coop/tribe_anims.cpp:637-645, 784, 814-835`):** `h_ThemeStop` (`:640`) requires `theme_host()` (`mode_id() == modes::kTribe`), dropping theme stop messages when Host leaves Tribe (Outfitter or Civ transition) so theme music loops indefinitely on Guests (missed by `BUG-0890`). Furthermore, `g_party_host_track` (`:784`) is a single scalar `uint32_t`: in Tribe Rivals, a second concurrent fire-pit party overwrites `g_party_host_track` (`:814`), causing the first party's `h_StopAudio` (`:825`) to drop its stop event.
3. **[LOW - PRESENT THREAD MUTATIONS] `TRIBE-19` (`mods/coop/tribe_species.cpp:350`, `mods/coop/tribe_rivals.cpp:1426`, `mods/coop/tribe_mirrors.cpp:278`, `mods/coop/tribe.cpp:7008`):** `species_tick`, `swap_tribe_species_ex`, `guest_state`, and `flying_fish_host_tick` run inside `tribe::tick` (`SK_EV_FRAME` / Present thread) and synchronously invoke `cCreatureAnimal::SetSpecies`, `GrowUp`, and `a_BundleCreate` (which rebuild rigs/models or spawn game objects), instead of deferring via `H->run_outside_frame` with `LiveRef` validation.

## Root cause
Unthrottled reliable hooks added in `BUG-1662`, incomplete `BUG-0890` audio-stop / Rivals multi-track handling, and synchronous native mutations missed in `BUG-1700`.

## Fix
- Throttle `h_CommunityEditorRotate` sends to ~10 Hz (or unreliable during drag + reliable on `h_CommunityEditorDrop`) with per-player rate limiting on `kCmdMoveTool`; use `send_unreliable_to` for periodic `kAnimSocialState` ticks (keeping reliable for `edge` transitions).
- Track active Host theme slots in a bitmask `g_theme_host_slots` so `h_ThemeStop` relays stops even outside `kTribe`; replace scalar `g_party_host_track` with `std::set<uint32_t> g_party_host_tracks`.
- Defer `SetSpecies`, `GrowUp`, and `a_BundleCreate` via `H->run_outside_frame` capturing `game::LiveRef`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe (20261210-200837), 0 faults).
- Unit tests + SPORE-lab: `tribe`, `rivals_tribe`, `tribe_planner` (tool rotation, Outfitter transition audio, species swap).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
