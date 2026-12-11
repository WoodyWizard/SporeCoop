---
id: BUG-1774
title: "Creature Visuals & Parts Diag: Cocoon VFX rendered sideways/unscaled due to Transform.flags == 0 (VIS-02) and parts::dump unchecked a_IsUnlocked/readable (CORE-16)"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-02 (cocoon.cpp), CORE-16 (parts.cpp))
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, creature, team
switch:
signature:
docs:
related:
---

## Report
1. VIS-02 (`cocoon.cpp:105-130`): `cocoon::effect_at()` leaves `*(uint16_t*)xf == 0`, causing Spore to ignore rotation and `shell_scale(c)` so partner cocoon shells/glows/hatches render sideways at scale 1.0.
2. CORE-16 (`parts.cpp:680-693`): `parts::dump('states')` reads `field<uint8_t>(items, 0xC)` without `readable(items, 0x10)` and invokes `a_IsUnlocked` without checking `a_IsUnlocked != 0`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Set `*(uint16_t*)xf = 7` in `cocoon.cpp:effect_at()`, and guard `readable(items, 0x10)` and `a_IsUnlocked != 0` in `parts.cpp:dump()`.

## Verification
- no-fail-run: code/ABI-verified audit fixes (`VIS-02` cocoon Transform flags, `CORE-16` parts dump null/readable guards).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `creature`, `team` (`20261211-013529`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
