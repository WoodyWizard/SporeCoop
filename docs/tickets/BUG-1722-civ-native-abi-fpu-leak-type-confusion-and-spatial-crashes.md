---
id: BUG-1722
title: "Civ Native ABI & Crashes: ApplyRelationship ST0 FPU leak, Civ_SetHiredAttackTarget cCity* type confusion, FireSuperweapon null/UAF, dirty EAX turret bools, civ_shots spatial check"
status: fixed
kind: crash
stage: Civ
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related: BUG-1322, BUG-1640, BUG-1673, BUG-1696, BUG-1698
---

## Report
Five independently verified (`objdump` + source) native ABI and memory-safety crash bugs in Civilization stage:
1. **[CRITICAL - x87 FPU STACK OVERFLOW] `mods/coop/civ_rivals.cpp:2154-2162` (`rel_apply_event`, `C1-1`):** Calls `Simulator::cRelationshipManager::ApplyRelationship` (`0x00D06280`) as `thiscall<void>` instead of `thiscall<float>`. `objdump` confirms `0x00D06280` delegates to `0x00D05DD0` and returns a `float` in `ST(0)` (`0x00D06251: fstp %st(0)`, `0x00BDC476: fstp %st(0)`). After 8 Guest comm diplomacy actions in Civ Rivals, the 8-register x87 stack overflows on Host and turns subsequent floating-point ops into `NaN`, corrupting physics/camera/UI and crashing.
2. **[CRITICAL - TYPE CONFUSION CRASH] `mods/coop/civ_rivals.cpp:2200-2201`, `data/symbols/overrides_dc04aee5.sym:1434` (`CIV-01`):** `host_apply_comm_action` (`0x91386D6C` Hire Nation to Attack) passes `target_civ` (`cCivilization*`) to `Civ_SetHiredAttackTarget` (`0x00BF0EB0`), which stores it as an intrusive_ptr in `[speaker_civ + 0x460]`. `objdump` confirms `0x00CFF0AA` calls `cCity::GetCivilization` on `edi` and passes `edi` (`cCity*`) to `0x00BF0EB0`, `cCivilization::RemoveCity` (`0x00BF47A4`) compares `[esi+0x460]` against removed `cCity*`, and NPC AI (`0x00BFA9AE`) reads `[esi+0x460]` as a `cCity*` target. Storing a `cCivilization*` causes type confusion when AI ticks and leaks the ref across city capture.
3. **[CRITICAL - NULL DEREF & RAW POINTER UAF] `mods/coop/civ.cpp:3071-3078, 3195-3201` (`CIV-02`):** Together-mode superweapon vote lambdas capture raw `void* civ` / `void* pc` without checking `game::mode_id() == modes::kCiv` or `game::stage_epoch(modes::kCiv)` on vote pass, causing a Host UAF if Host loads a save, opens an Editor, or exits Civ while a vote is open. Furthermore, `civ.cpp:3076` passes `has_target ? p.data() : nullptr` to `o_FireSW` (`0x00BF8BB0`), whereas `objdump` confirms `0x00BF8C32: movss (%edi), %xmm0` dereferences `target` unconditionally without a null check.
4. **[HIGH - DIRTY UPPER-24-BIT EAX BOOL RETURN] `mods/coop/civ.cpp:3576, 3225`, `mods/coop/civ_internal.h:249` (`C1-4`):** `guest_turrets` calls `thiscall<uint32_t>(a_PlaceTurretSlot, city, slot_idx) != 0` and `AddTurret_t` returns `int`. `objdump` confirms both `CivCity_PlaceTurretSlot` (`0x00BE3C0F`) and `City_AddTurret` (`0x00BE3AD7`) return `bool` via `xor %al, %al`, leaving the upper 24 bits of `EAX` dirty with a non-zero heap pointer. Occupied slots evaluate as `true`, skipping the fallback and miscounting turrets.
5. **[HIGH - UNCHECKED `-0x34` SPATIAL ARITHMETIC] `mods/coop/civ_shots.cpp:243, 614-628` (`CIV-14`):** `h_ToolMouseUp` (`line 622`) and `fire_local` (`line 243`) still execute `void* o = (uint8_t*)owner - kVSpatial; if (vtable_in_game(o) && game::noun_id(o) ...)` without `shot_obj_ok(o, owner)` (`game::listed(o)`), missing the `BUG-1322` crash guard added to `fire_observed` when a non-`+0x34` spatial owner (such as a `cCity` superweapon) fires or stops.

## Root cause
Calling-convention/type mismatches against `SporeApp.exe`, raw-pointer capture across asynchronous vote callbacks, and incomplete rollout of the `BUG-1322` listed-object check.

## Fix
- Change `civ_rivals.cpp:2161` to `(void)thiscall<float>(a_RelApply, rm, polA, polB, event_id, scale);`.
- In `civ_rivals.cpp:2191-2208`, reject `speaker_pid >= 0`, carry `target_city_idx` (or resolve a live non-capital `cCity*` of `target_civ`), pass `cCity*` to `a_CivSetHiredTarget`, and fix the symbol comment in `overrides_dc04aee5.sym:1434`.
- In `civ.cpp:3071-3078, 3195-3201`, capture `stage_epoch(modes::kCiv)` instead of raw `civ`/`pc`, re-verify mode + epoch and re-fetch `player_civ()` in the vote callback, and always pass a valid `p.data()` pointer to `o_FireSW`.
- Change `a_PlaceTurretSlot` call to `thiscall<uint8_t>` and `AddTurret_t`/`h_AddTurret` return type to `bool` (or `uint8_t`).
- Use `shot_obj_ok(o, owner)` in `civ_shots.cpp:243` and `civ_shots.cpp:622`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp` covering vote epoch invalidation and turret return handling; `re_lint` and `ratchet_lint` clean.
- Live SPORE-lab `rivals_civ` (trigger >= 10 Guest comm diplomacy actions + Hire Nation to Attack, verifying zero NaN corruption and valid city target) and `civ` superweapon vote + turret sync runs.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
