---
id: BUG-1708
title: "Creature Revive: BUG-1651 Host-in-Editor guest revive dead, leave slot-reuse lockout, and false 2s party wipe"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 74d67ba3
tests: make test, creature_revive, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related: BUG-1651, BUG-1685
---

## Report
1. **[CRITICAL - REGRESSION] `CRE-01` (`mods/coop/revive.cpp:497-504, 627-640, 738-750`, `mods/coop/coop.cpp:3319-3332`, `mods/coop/puppets.cpp:465`):** `BUG-1651`'s Host-in-Editor Guest-to-Guest revive branch (`revive.cpp:627-640`) calls `C.peers()`, which filters every remote through `same_place(st)` (`s.mode == g_mode && s.world == g_world`). While Host is in `modes::kEditor`/`kEdit`, every Guest in `modes::kCreature` fails `same_place(st)`, so `C.peers()` always returns `{}`. On the very next frame after `K_DOWN` activates `g_watch[v]`, `host_tick()` hits `!peer(v)` (`:498`), sets `g_watch[v].active = false` without sending `K_RESULT`, and preserves `w.id = id`. Because `begin_ok(w, id)` requires `int32_t(id - w.id) > 0`, all subsequent 1 Hz `K_DOWN` retries are rejected even after Host exits Editor, trapping the downed Guest immobilized at 1 HP for 70 s with no "DOWN" tag.
2. **[HIGH - SLOT REUSE LOCKOUT] `CRE-12` (`mods/coop/revive.cpp:155-168, 738-741`):** `revive::on_player_leave(id)` checks `if (id < kMaxPlayers && g_watch[id].active)` (`:163`), skipping `g_watch[id] = {}` when the departing player's watch is inactive (`w.id == N`). A newcomer reusing slot `id` starts at `g_serial = 0`, so their first `N` knockouts (`id = 1..N`) are silently rejected by `begin_ok`.
3. **[HIGH - FALSE PARTY WIPE] `CRE-13` (`mods/coop/revive.cpp:320-325, 505-518, 627-655`):** When Host enters Creature Editor (`:627-640`) or is momentarily without an avatar mid-respawn (`:642-655`), `host_tick(now, nullptr, peers)` sets `host_standing = false` (`:505`). In a 2-player game with a downed Guest, `wipe_due()` fires after 2 s (`:512-518`), killing the Guest and charging 10% DNA while Host is alive in Editor or respawning. Furthermore, `down_now()` (`:320-325`) checks `C.peers()` without verifying `standing(p)`, putting a Guest into a doomed 2 s knockout (and 10% DNA penalty) when Host is already `PF_DEAD`.

## Root cause
`revive::Ctx::peers` assumed `g_mode == kCreature` instead of allowing Host-in-Editor matching, `host_tick` treated `!avatar` in Editor/respawn as downed, and `on_player_leave` only reset active watches.

## Fix
- In `coop.cpp:3319-3332`: when Host is in `kEditor`/`kEdit`, match peers with `st.mode == modes::kCreature && st.world == g_world && g_world != 0` (instead of `same_place(st)`).
- In `revive.cpp:163`: unconditionally reset `g_watch[id] = {};` whenever `id < kMaxPlayers` in `on_player_leave(id)`.
- In `revive.cpp:505-518`: treat `is_host() && in_editor()` (and brief Host respawn grace) as `standing_any = true` so `wipe_due()` does not kill a downed Guest; in `down_now()` (`:321`), require `standing(p)`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/revive_tests.cpp` covering Host-in-Editor peer matching, leave+rejoin `w.id` reset, Editor/respawn non-wipe, and `down_now()` with dead peer.
- SPORE-lab: `creature_revive`, `creature_editor` (3p).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
