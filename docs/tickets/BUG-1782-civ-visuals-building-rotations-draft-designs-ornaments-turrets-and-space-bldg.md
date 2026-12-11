---
id: BUG-1782
title: "Civ & Space Building Visuals: Building rotations unsynced & free 100% repair (CIV-07), Draft raw keys (CIV-08), ornament 5m mismatch & turret slot jump (CIV-16), city rename drop (CIV-17), wrong Space building model (VIS-03), captured building design stuck (VIS-13)"
status: open
kind: bug
stage: Civ
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CIV-07, CIV-08, CIV-16, CIV-17, VIS-03, VIS-13)
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. CIV-07 (`civ.cpp:4788`): rotating a damaged building destroys/rebuilds at 100% HP and rotations never replicate to Guests.
2. CIV-08 (`civ_rivals.cpp:4042,4144`): `SK_DRAFT_APPLY` writes raw Host keys without creation resolution.
3. CIV-16 (`civ.cpp:3559,4904`): `guest_ornaments` 5.0m match ignores 0.5-4.9m nudges; turret delta ignores placed slot.
4. CIV-17 (`civ.cpp:5070`): Together Guest city rename dropped if civ name/anthem also touched.
5. VIS-03 (`civ.cpp:4192`): Space colony building relay picks first building in `species_line` instead of matching building type.
6. VIS-13 (`civ_own_designs.cpp:236`): captured/shared buildings skip `reconcile` and stay stuck on Guest's design.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Rotate buildings in place when `dist <= 1.0f` and preserve HP on moves; resolve drafted keys via `host_design`/`species::design`; tighten ornament match to `0.5f` and send turret positions/slots; strip only `2u|4u` bits for Together Guest rename; match `space_building_did(b)` in `apply_space_building_model`; allow `reconcile` when `g_own.count(b)` is true.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
