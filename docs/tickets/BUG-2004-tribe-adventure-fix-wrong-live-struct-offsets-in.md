---
id: BUG-2004
title: Tribe, Adventure: fix wrong live struct offsets in tribe_abilities (+0x230/+0x04) and inverted GetMarkerForObject symbol
status: fixed
kind: bug
stage: Tribe, Adventure
reported: 2026-12-22
source: Wave 2 binary-truth audit against SporeApp.exe
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 4ef00da2
tests: tools/tests/binary_truth_check.py, rivals_tribe_abilities_pets, adventure_shared
signature:
docs:
switch: none (wrong binary offsets and symbol address; no behavioral toggle to preserve broken memory reads)
related: BUG-1986, BUG-1873
---

## Report
Binary-truth verification of every struct offset and symbol used by Tribe and Galactic Adventures against the live `SporeApp.exe` binary (`dc04aee5`) exposed two live wrong offsets introduced in `0.8.9.1` (`BUG-1986`) plus one inverted symbol address in `march2017_dc04aee5.sym`:
1. `mods/coop/tribe_abilities.cpp` read `cTribeHut::mpTribe` at `+0x164` instead of `+0x230`, causing `tribe_from_hut` / hut-ability lookups to read garbage instead of the owning `cTribe*`.
2. `mods/coop/tribe_abilities.cpp` read `SocialSession` state at `+0x4C` (a float timer) instead of `+0x04` (`int32_t` state), corrupting tribal social-session phase detection.
3. `data/symbols/march2017_dc04aee5.sym` mapped `Simulator::cScenarioData::GetMarkerForObject` to `0x00F3D620` (which is the inverse lookup) instead of `0x00F3DB10`.

## Root cause
Offsets `+0x164` / `+0x4C` in `tribe_abilities.cpp` and `0x00F3D620` in `march2017_dc04aee5.sym` were not pinned against the disassembled `SporeApp.exe` instructions in `tools/tests/binary_truth_check.py`.

## Fix
- Fixed `cTribeHut::mpTribe` offset from `+0x164` to `+0x230` and `SocialSession` state offset from `+0x4C` to `+0x04` in `mods/coop/tribe_abilities.cpp`.
- Corrected `Simulator::cScenarioData::GetMarkerForObject` from `0x00F3D620` to `0x00F3DB10` in `data/symbols/march2017_dc04aee5.sym`.
- Added live-binary and pinned ground-truth regression checks for all three addresses/offsets in `tools/tests/binary_truth_check.py` so any future drift fails `make test`.

## Verification
- FAIL before fix: `SporeApp.exe` binary disassembly showed `cTribeHut::mpTribe` at `+0x230`, `SocialSession` state at `+0x04`, and `GetMarkerForObject` at `0x00F3DB10`.
- PASS `python3 tools/tests/binary_truth_check.py` (live Spore install + pinned ground truth).
- PASS `make test` and live lab verification `out/lab/20261222-105725` (`adventure_shared`, `rivals_tribe_abilities_pets`).

## History
- 2026-12-22: filed and fixed during Wave 2 binary-truth audit.
- 2026-12-22: released in 0.8.10.
