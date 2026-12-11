---
id: BUG-1729
title: "Space & Squadron Crashes: squadron attacker-kCombat OOB, make_cargo null AnimalMgr, and dip near null empire"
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
related: BUG-0790, BUG-1567, BUG-1626, BUG-1673, BUG-1703, BUG-1752
---

## Report
Three verified native crash and null-dereference bugs in Space and Squadron (`objdump`-verified on `SporeApp.exe`; companion `gamefixes.cpp` Space null-empire/species engine sites tracked in `BUG-1752`):
1. **[HIGH - BLIND `attacker - kCombat` OOB READ] `mods/coop/squadron.cpp:391-428` (`C1-2`):** `h_TakeDamage` computes `void* att = attacker ? (uint8_t*)attacker - kCombat : nullptr` (`kCombat = 0x508`) assuming every `cCombatant*` is a `cGameDataUFO`, and passes `att` into `is_own_posse(att)` (`line 427`), which unconditionally reads `F<int>(u, kType)` (`att + 0x714`) with no `ToGameData` vcall, no `live()`/`listed()` check, and no `skg::readable()`. When a planet turret, building, city, or vehicle hits a mirrored UFO, this reads out of bounds (`0xC0000005`).
2. **[HIGH - NULL `this` CRASH IN `make_cargo`] `mods/coop/space_trade.cpp:1221-1223` (`SP-A07`):** The animal cargo branch checks `a_AnimalCargo && a_AnimalMgr`, calls `void* mgr = cdecl_call<void*>(a_AnimalMgr);`, and passes `mgr` straight to `thiscall<void>(a_AnimalCargo, mgr, ...)` without checking `if (mgr)` (unlike the plant branch immediately below at line `1226`).
3. **[LOW - NULL `empire_of()` DEREF] `mods/coop/space_diplomacy.cpp:1551-1553` (`C2-4`):** `coop.space dip near` dereferences `F<uint32_t>(e, 0xB0)` without checking `if (!e) continue;`.

## Root cause
Unsafe raw offset subtraction on polymorphic `cCombatant*` in `squadron.cpp`, and missing null checks on native singleton/lookup getters in `space_trade.cpp` and `space_diplomacy.cpp`.

## Fix
- In `squadron.cpp:h_TakeDamage`, resolve `att` via `cCombatant::ToGameData` (`vcall<void*>(attacker, 3)` after `readable_vt`), verify `live(att)` / `noun_id == kUfoNoun`, and add `skg::readable(u, kType + 4)` in `is_own_posse`.
- Add `if (!mgr) return nullptr;` in `space_trade.cpp:1223` and `if (!e) continue;` in `space_diplomacy.cpp:1551`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests + `re_lint`; live SPORE-lab `space`, `rivals_space`, `space_fleet_leader`, and planet-combat runs verifying zero crashes on orphaned tech-5 stars and turret-vs-UFO combat.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
