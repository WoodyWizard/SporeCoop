---
id: BUG-1695
title: "Space & Squadron Ghidra ABI: SpawnUFO 3-arg crash, clear_fx_tools AddRef leak, dead noun IDs / cCity+0x2BC vector corruption, Supersizer/BeamDown contract"
status: fixed
kind: bug
stage: Space
reported: 2026-12-09
source: Post-v0.8.7 Ghidra ABI Audit (Auditor 1 - 35 symbols, 27 hooks against GOG 2024 SporeApp.exe)
role: both
versions: 0.8.7
fixed_in: 0.8.7.1
branch: main
commits: 3dba71e9
tests: tests/space_tests.cpp, tests/space_rivals_tests.cpp, space, rivals_space, space_fleet_leader, space_fleet_host_leaves, space_editor_colonies
switch: none (post-v0.8.7 Ghidra ABI fix)
signature:
docs:
related: BUG-1657, BUG-1666, BUG-1667, BUG-1671, BUG-1676
---

## Report
Post-release Ghidra ABI audit of all new v0.8.7 Space and Squadron hooks/calls identified 4 confirmed native ABI bugs (1 instant crash) plus 5 defensive hardening gaps:
1. **[CRITICAL - INSTANT CRASH] `mods/coop/squadron.cpp:1696` (`Simulator::SpawnUFO` `0x0102ACC0`):** Called with 5 arguments and `epol` by value (`6, epol, pos, key, 0`), whereas `SpawnUFO` is 3-arg `cdecl(int type, const uint32_t* empireID, const uint32_t* modelKey)` and unconditionally dereferences arg2 (`MOV EAX, [ECX]` at `0x0102ACF2`). Instant Access Violation whenever any partner escort or Mini-U ship syncs.
2. **[HIGH - MEMORY LEAK] `mods/coop/squadron.cpp:62` (`clear_fx_tools`):** Calls `vcall(ptr, 1)` (`DefaultRefCounted_AddRef` at `0x00804A00`) instead of `vcall(ptr, 2)` (`DefaultRefCounted_Release` at `0x008342E0`), leaking every cached `cSpaceToolData` object.
3. **[HIGH - DEAD NOUN IDs & VECTOR CORRUPTION] `mods/coop/spacecoop.cpp:2917, 4190-4195` (`h_AbductHit`, `TFX_MIND_ERASE`):** Compares against nonexistent noun IDs `0x02446194` and `0x018C90E8` (real `cCity` = `0x018C43E8`, real `cGameDataUFO` = `0x018EBADC`). Furthermore, `cCity + 0x2B8/+0x2BC/+0x2C0` is an `eastl::vector` of peace zones (`0x00BDF530`), not a scalar hostility flag: zeroing `+0x2BC` would set `mpEnd = nullptr` while `mpBegin != nullptr` and crash on iteration.
4. **[MEDIUM - BROKEN MESSAGE CONTRACT] `mods/coop/spacecoop.cpp:3340-3363, 4232-4246` (`kMsgSupersizer`, `kMsgBeamDown`):** `SpaceToolListener_HandleMessage` (`0x01051860`) ignores `param_3` for `0x06565534` (reads `float[3]` from `listener+0x10..0x18`) and does not handle `0x05E4F788` (handled in `SpaceGameUI`).
5. **[HARDENING]** Vtable readability check before `vcall` (`spacecoop.cpp:4090, 4130`), `WC_COLONY_OP` Demolish Colony city lookup (`spacecoop.cpp:4135`), null-safe `active_planet()` before `o_Eradicate` (`space_eco.cpp:921`), weapon filter on `h_FireTool` (`squadron.cpp:571`), and sector-bounds check via `spacecoop::star_record()` (`space_diplomacy.cpp:639`).

## Root cause
Signature and struct-layout mismatches against `SporeApp.exe` introduced during the v0.8.7 Space/Squadron feature expansion.

## Fix
- Fixed `Simulator::SpawnUFO` escort spawn in `mods/coop/squadron.cpp` to 3-arg `cdecl(6, &epol, (void*)key)` + `game::set_object_position` and loco `Teleport`; tightened `h_FireTool` / `replay_player_fx` weapon filtering via `is_broadcastable_player_fx_tool`.
- Fixed `clear_fx_tools` in `mods/coop/squadron.cpp` to call `vcall<uint32_t>(ptr, 2)` (`Release`) instead of slot 1 (`AddRef`), with pointer and vtable readability checks.
- Replaced nonexistent noun IDs `0x02446194` / `0x018C90E8` in `mods/coop/spacecoop.cpp` with real `cCity` (`0x018C43E8`) and `cGameDataUFO` (`0x018EBADC`); removed `cCity + 0x2BC = 0` vector corruption and replaced `TFX_MIND_ERASE` with safe `cCombatant + 0x28` last-attacker clearing + `Release`.
- Fixed `kMsgSupersizer` (`0x06565534`) contract in `mods/coop/spacecoop.cpp` to read/restore `g_tool_listener+0x04..0x18`, removed dead `kMsgBeamDown` SpaceToolListener send, added `readable_vt` checks, fixed `WC_COLONY_OP` Demolish Colony city resolution, null-checked `active_planet()` in `space_eco.cpp`, and switched `space_diplomacy.cpp` to bounds-checked `spacecoop::star_record()`.

## Verification
- no-fail-run: Ghidra ABI audit bugs verified via unit tests and live multi-instance SPORE-lab runs.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`).
- PASS: out/lab/20261209-161752 (`space`, `rivals_space`, `space_fleet_leader`, `space_fleet_host_leaves`, `space_editor_colonies`, 18/18 PASS).
- PASS: out/lab/20261209-162427 (`mixed` 0.8.6 <-> current, 7/7 PASS).

## History
- 2026-12-09: opened from post-v0.8.7 Ghidra ABI audit.
- 2026-12-09: fixed in `3dba71e9` and verified via unit tests + SPORE-lab.
- 2026-12-09: released in 0.8.7.1.
