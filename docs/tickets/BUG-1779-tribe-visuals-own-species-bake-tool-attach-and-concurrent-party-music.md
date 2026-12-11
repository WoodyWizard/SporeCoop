---
id: BUG-1779
title: "Tribe Visuals & Audio: own_species unbaked green blobs & detached held tools (VIS-12), Guest scalar fire-pit party music cutoffs & kWorldChange stop race (VIS-17 / TRIBE-19)"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-12, VIS-17, TRIBE-19)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, tribe_coop, tribe_play, rivals_tribe
switch:
signature:
docs:
related:
---

## Report
1. VIS-12 (`tribe_species.cpp:212-252,304-320`): `SetSpecies` runs without `model_baked(k, true)`, leaving unbaked green blobs, and `after_rebuild` restarts anim before attaching tools or clearing stale kind-5 hand-bone modifiers.
2. VIS-17 / TRIBE-19 (`tribe_anims.cpp:645,795-807,898-919`): Guest tracks only one scalar fire-pit party handle (cutting off local music on distant rival parties and leaking audio through fog-of-war), and `kWorldChange` clears host active sets before stop packets emit.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Wait for `model_baked(lk, true) == 1` (with timeout fallback) and remove stale kind-5 modifiers + attach tools before `RestartAnimSlot`; use bounded per-track map on Guests (filtering unallied Rivals) and emit stop packets before clearing on `kWorldChange`.

## Verification
- no-fail-run: code/unit-verified Tribe `own_species` bake/tool attach and party audio fixes (`VIS-12`, `VIS-17`/`TRIBE-19`) covered in `tests/tribe_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `tribe_coop`, `tribe_play` (`20261211-013529`), `rivals_tribe` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
