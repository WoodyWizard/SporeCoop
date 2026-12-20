---
id: BUG-1969
title: Tribe: guest social tests mislabel Horns and Didgeridoos and miss swapped HUD keys
status: fixed
kind: test
stage: Tribe
reported: 2026-12-19
source: Local instrument audit against stock game data and guest HUD
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5ab7992a, b1bc4217, b6beca4c
tests: binary_truth_check, guest_befriend_tribe, tribe_duet
switch: none (test and binary-truth verification only)
signature:
docs: docs/re/tribe.md
related: BUG-1561, BUG-1683
---

## Report
Tribe documentation and guest social tests disagreed on which rack slots map to Wooden Horns and Didgeridoos, and did not verify the native combat row key order (where HUD key 1 is Stone Axes slot 1 and HUD key 2 is Flaming Torches slot 0).

## Root cause
Stock game data in `Data/PatchData.package` (`0x04292F52` -> `0x051CDDBC` -> `0xC85C1F8B`), `Data/Locale/en-us/Text.package`, and `SporeApp.exe` (`0x00DA2134..0x00DA21D3`) assign Social row 0 to `(slot 3, type 5, Wooden Horns)`, `(slot 4, type 6, Maracas)`, `(slot 5, type 7, Didgeridoos)` and Combat row 1 to `(slot 1, type 0x3B, Stone Axes)`, `(slot 0, type 0x3A, Flaming Torches)`, `(slot 2, type 0x2B, Throwing Spears)`. Earlier test comments and docs mixed up rack IDs with HUD columns.

## Fix
- `docs/re/tribe.md`, `BUG-1561`, `BUG-1683`: documented exact rack-to-slot and HUD key mappings (`5ab7992a`, `b1bc4217`).
- `tools/tests/binary_truth_check.py`: pinned and verified all three Social instrument racks and all three Combat weapon racks against live `SporeApp.exe` and `.package` files.
- `tools/tests/coop_guest_befriend_tribe.py` & `tools/tests/coop_tribe_duet.py`: generalized `check_tool_bar` to verify both Social row 0 and Combat row 1 slots, ability types, and real HUD keys on both host and guest (`5ab7992a`, `b6beca4c`).

## Verification
- no-fail-run: binary-truth and test-mapping correction verified directly against GOG 2024 `SporeApp.exe`, `PatchData.package`, `Text.package`, and live two-instance HUD inspection.
- PASS `python3 tools/tests/binary_truth_check.py` (OK on live Spore install), `out/lab/20261219-145505` (`guest_befriend_tribe`, `tribe_duet`), and `out/lab/20261219-182653` (`guest_befriend_tribe`, 0 faults).

## History
- 2026-12-19: opened, verified against game packages and live HUD, fixed in `5ab7992a`, `b1bc4217`, and `b6beca4c`.
- 2026-12-19: released in 0.8.9.
