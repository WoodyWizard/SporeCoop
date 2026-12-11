---
id: BUG-1711
title: "Creature Rivals: Host shared-kill extinction, Editor TurnAgainst erase & race stall, nest migration save corruption, preserved nests, family scale, and draft/tick bugs"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, creature_revive, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related: BUG-1651, BUG-1652, BUG-1675, BUG-1678, BUG-1687
---

## Report
1. **[HIGH - EXTINCTION DESYNC] `CRE-05` (`mods/coop/creature_rivals.cpp:1784-1806, 1830-1838`, `handle_host_rel_event`):** When Guest kills 1-2 members of species X (swallowed from Host's native table) and Host deals the final shared kill (`ko.became_extinct == true` at `:1792`), line `:1794` (`if (!ko.became_extinct && ...)`) is skipped and line `:1806` returns `false` without calling `host_write_player0_entry` or `o_MakeExtinct(creature)`. Guests see species X extinct while Host's herds keep respawning (`mbExtinction == 0`). Same omission when `social.cpp:1868` (`K_SOLO`) passes `creature == nullptr` and line `:1835` skips `if (o_MakeExtinct && creature)`.
2. **[HIGH - EDITOR ERASE / STALL] `CRE-06` (`mods/coop/creature_rivals.cpp:2428-2457, 2754, 2870-2871, 2920`):** When Host is in Creature Editor (`!game::in_creature_stage()`), Guest `TurnAgainst(X, Host)` deducts 25 Influence and updates `by_player[0][X]` but skips `host_write_player0_entry` (`:2437`). On Editor exit, `host_sync_native_to_player0()` (`:2920`) overwrites `by_player[0][X]` from Host's unmodified native table, erasing Guest's paid action. Additionally, `tick()` returns at `:2871` (stalling Guest Brain-4 Race win detection and Draft start) and `kSkNestMigrate` (`:2754`) drops Guest migrations while Host is in Editor.
3. **[HIGH - SAVE CORRUPTION / DESYNC] `CRE-07` (`mods/coop/creature_rivals.cpp:1511-1529, 1538-1565, 2651-2669, 2754-2780`):**
   - Host `kSkNestMigrate` (`:2765-2774`) zeroes `orig_species_profile`/`saved_evo`/`saved_scale` without restoring old `g_nests[from].herd`, permanently mutating Host's solo save.
   - Guest (`:1517-1518`) overwrites `g_nests[me].herd` without resetting `orig_species_profile`, so `:1538` skips saving Nest 2's wild species and `save_start()` later writes Nest 1's species into Nest 2.
   - Host `kSkNestMigrate` (`:2759-2766`) never checks `g_saved_players`, `is_epic_herd(nh)`, or extinct (`+0x190 != 0`), and stores raw wire `npos` instead of `herd_nest_pos(nh)` (drifting up to 18 m and breaking `herd_owner()`'s `< 5.0f` check).
   - If Host rejects `kSkNestMigrate`, `kSkAssign` (`:2653-2667`) compares against `last_host_assign_pos`, not `nest_pos`, so Guest never reverts.
4. **[MEDIUM - RECONNECT PROTECTION GAP] `CRE-22` (`mods/coop/creature_rivals.cpp:407-427, 596-634`):** `herd_owner()` and `creature_family_owner()` only inspect `g_nests[0..3]`, ignoring disconnected players' preserved nests in `g_saved_players` and allowing Host or Neutral Guests to kill their family and eat their eggs.
5. **[MEDIUM - NATIVE ABI / WRONG SCALE] `CRE-23` (`mods/coop/creature_hp.cpp:197-257`, `h_Scale`):** `h_Scale` sets `g_ps_override = sp` (`:238`) before calling `o_Scale` (`0x00C04B50`). Verified via `objdump` at `0x00C04C54..0x00C04C9A`: when `c->mSpeciesProfile == PlayerSpecies()`, `o_Scale` calls `GetAvatar()` (`0x00B1FD00`, Host's avatar) and multiplies by `BrainScaleFactor(host_brain_level)` (`0x00C0B5A0`), scaling Guest rival families by Host's brain level instead of Guest's.
6. **[LOW - DRAFT / PACK / DEAD CODE] `CRE-35` (`mods/coop/creature_rivals_logic.h:26`, `mods/coop/creature_hp.cpp:420-454, 514-529`, `mods/coop/creature_rivals.cpp:2847-2851, 2859-2863`):** `kMaxReportedParts = 64` truncates Guest Draft part lists; `pack_defend` (`creature_hp.cpp:514-529`) orders baby nestmates (`+0xB34 != 1`) to attack and `rivals_pack_member_owner`/`rivals_attacker_owner` (`:420-452`) miss `g_pack_rebind` members by calling `pack_owner_of(hid)` instead of `pack_owner_of_creature`; `creature_rivals::tick()` (`:2847-2851, :2859-2863`) contains duplicate copy-pasted early returns that skip clearing `g_last_minimap` on stage exit.

## Root cause
Incomplete state restoration, Host-only native-table assumptions, and copy-paste errors across `creature_rivals.cpp` and `creature_hp.cpp`.

## Fix
- Call `host_write_player0_entry` and `o_MakeExtinct` (or `cHerd_SetExtinct` `0x00C6AED0` on matching herds when `creature == nullptr`) on Host shared-kill extinction.
- Queue player-0 native table writes in `g_pending_p0_writes` while `!in_creature_stage()` and flush before `host_sync_native_to_player0()` on Editor exit; run Guest race-win checks and queue `kSkNestMigrate` while Host is in Editor.
- Add `restore_nest_herd(PlayerNest&)` before reassigning nests on Host and Guest; validate `g_saved_players`, `!is_epic_herd`, and `+0x190 == 0`; store `herd_nest_pos(nh)`; compare `host_pos` against `g_nests[e.player_id].nest_pos` in `kSkAssign`.
- Check `g_saved_players` in `herd_owner()`/`creature_family_owner()` (returning preserved sentinel `254`).
- Rescale `is_rival_fam` `o_Scale` output by `BrainScaleFactor(guest_brain) / BrainScaleFactor(host_brain)` in `creature_hp.cpp`.
- Raise `kMaxReportedParts` (e.g. 256), filter `+0xB34 == 1` and use `pack_owner_of_creature` in `creature_hp.cpp`, and delete duplicate lines `2847-2851, 2859-2863` in `creature_rivals.cpp`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/creature_rivals_tests.cpp` and `tests/creature_hp_tests.cpp`.
- SPORE-lab: `rivals_creature`, `rivals_creature_editor`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
