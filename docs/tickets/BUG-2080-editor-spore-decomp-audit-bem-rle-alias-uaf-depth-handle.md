---
id: BUG-2080
title: editor: fix 6 Creations, .bem RLE chunk framing, species alias UAF, and Creature Editor depth handle bugs from spore-decomp audit
status: fixed
kind: crash
stage: Editor
reported: 2026-12-23
source: spore-decomp cross-audit (P0-03, P0-24, P1-48, P1-49, P1-50, P1-51)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: 155127d2 17092fc1
tests: make test, editor_depth
signature: 0x0046C82A
docs:
related: BUG-0452, BUG-0871
---

## Report
Cross-auditing SporeCoop against `spore-decomp` uncovered 6 critical Editor / Creations / binary-format bugs:
- `P0-03`: `creations.cpp` `alias_tick` mutated `mSpecies` raw pointers directly, risking `Teardown()` double-free and `UpdateProfile` UAF.
- `P0-24`, `P1-50`, `P1-51`: `.bem` (`WriteRLE`/`ReadRLE`) 2048-byte chunk framing (`uint16_t chunk_len` headers + persistent RLE state across chunks), raw header bytes `0..17` in `model_paint.h`, and RLE-encoded `CreatureData::mPayload` in `align_species_data()` were parsed as flat unchunked streams, missing unknown parts (`0x0046C82A` bake crash) and risking `chunk_len` corruption.
- `P1-48`: `editor_depth.cpp` `is_vertebra()` checked `modelOrientToSurfaces` (`0x2FF325CD`, bit 0) instead of `modelIsVertebra` (`0xAFFF3A14`, bit 7) and swapped Ball/Socket connector names.
- `P1-49`: `editor_depth.cpp` mirrored `+0x3E4` (`mpAsymmetricRigblock`) unconditionally ignoring `UsingSymmetry()` (`+0x4F`), set `Transform::mFlags |= 1` instead of `|= 4`, and bypassed `cSPEditorBlock::SetPosition` (skipping handles, effects mask, and Havok physics body updates).

## Root cause
Binary `.bem` / `CreatureData` stream framing and `cSPEditorBlock` attribute bit indices / symmetry fields differed from the retail `SPEditorResourceFactory` and `SPEditorBlock` implementations.

## Fix
1. Replaced raw `mSpecies` pointer aliasing in `mods/coop/creations.cpp` with a safe `FindProfile` (`0x004DF740`) lookup redirect (`P0-03`, `155127d2`).
2. Implemented exact `.bem` / `CreatureData` `ReadRLE` / `WriteRLE` (matching EP1 `0x004BF7E0` / `0x004BF5E0` with 2048-byte `chunk_len` framing and byte-18 payload start) across `mods/coop/model_paint.h` and `mods/coop/creations.cpp` (`P0-24`, `P1-50`, `P1-51`, `155127d2`).
3. Fixed `mods/coop/editor_depth.cpp` to use `kPropIsVertebra = 0xAFFF3A14u` (bit 7), fixed Ball/Socket names, gated mirroring on `UsingSymmetry()` / `+0x3E0`, and invoked `cSPEditorBlock::SetPosition` (`H->rebase(0x00449360u)`) (`P1-48`, `P1-49`, `17092fc1`).
4. Added unit coverage in `tests/editor_depth_tests.cpp` and `tests/core_tests.cpp`.

## Verification
PASS: `make test` (all 10 suites including `editor_depth_tests`) and live Creature Editor lab test `out/lab/20261223-203616` (`editor_depth` PASS in 104 s, 0 faults).
no-fail-run: verified against retail EP1 `SporeApp.exe` disassembly, unit tests, and live `editor_depth` run `out/lab/20261223-203616`.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `155127d2` and `17092fc1`.
- 2026-12-23: released in 0.8.11.
