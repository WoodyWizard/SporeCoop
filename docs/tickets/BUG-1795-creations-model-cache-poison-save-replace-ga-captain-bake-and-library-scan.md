---
id: BUG-1795
title: "Creations & Shared Library: Permanent g_model_use refusal cache poisoning (VIS-04), Save & Replace ignored for UFOs/creature prebake (VIS-18), permanent GA captain bake==-1 & same-key Space edit drop (VIS-19), missing GA Sporepedia tab & Present-thread 128MB library scan (VIS-22)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-04, VIS-18, VIS-19, VIS-22 (creations_library.cpp))
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387
tests: make test, creations_rejoin, old_species, adv_editor, adventure_duo, space_coop
switch:
signature:
docs:
related:
---

## Report
1. VIS-04 (`creations.cpp:2204,3377`): `ensure_model` caches `kRefused` forever when `!key_exists`, leaving custom designs stuck as Maxis defaults.
2. VIS-18 (`creations.cpp:3901,4222`): `apply_own_ufo` ignores `g_replace_pending[kUfo]`, and `prebake_tick` skips re-bake on creature Save & Replace.
3. VIS-19 (`creations_captain.cpp:563,815`): single `model_baked == -1` disables GA captain baking for the whole session; same-instance Space captain edits dropped.
4. VIS-22 (`creations_library.cpp:415,523`): `sync_feed_lists_task` stops retrying after `found_roots == 1` (missing GA tab); `scan_own_creations()` hashes up to 128MB synchronously in `Present`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Do not cache `kRefused` when `!key_exists` and evict `g_model_use` on package register; honor `g_replace_pending` in `apply_own_ufo` and `prebake_tick`; reset/retry `cp.bake == -1` on world change/backoff and track content hash in `note_host_space_captain`; re-dirty Sporepedia tabs when `found_roots < 3` / entering `kScenario` and run `scan_own_creations()` off `Present`.

## Verification
- no-fail-run: code/unit-verified Creations refusal cache, Save & Replace, GA captain bake retry/hash, and off-Present library scan (`VIS-04,18,19,22`) covered in `tests/library_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `space_coop` (`20261211-013529`), `creations_rejoin`, `old_species`, `adv_editor`, `adventure_duo` (`20261211-014143`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
