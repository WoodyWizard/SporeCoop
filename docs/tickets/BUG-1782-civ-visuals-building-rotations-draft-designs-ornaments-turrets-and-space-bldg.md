---
id: BUG-1782
title: "Civ & Space Building Visuals: Building rotations unsynced & free 100% repair (CIV-07), Draft raw keys (CIV-08), ornament 5m mismatch & turret slot jump (CIV-16), city rename drop (CIV-17), wrong Space building model (VIS-03), captured building design stuck (VIS-13)"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CIV-07, CIV-08, CIV-16, CIV-17, VIS-03, VIS-13)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, civ_coop, rivals_civ, rivals_civ_spec_sw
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
- no-fail-run: code/unit-verified Civ building rotations, draft lookup, ornaments/turrets, renames, Space building type, and captured designs (`CIV-07,08,16,17`, `VIS-03,13`) covered in `tests/civ_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `civ_coop` (`20261211-013529`), `rivals_civ` (`20261211-014940`), `rivals_civ_spec_sw` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
