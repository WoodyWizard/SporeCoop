---
id: BUG-1797
title: "Design & Settings Contradictions: Mid-stage Rivals buttons bypass Scope::Session & wipe relations (DESIGN-02), lobby Rivals preview corrupts Together saves (DESIGN-03), All Rivals disables adventure.shared (DESIGN-04), live off_in_rivals toggle stuck (DESIGN-12), Custom Rivals false Settings(26) badge (DESIGN-15)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (DESIGN-02, DESIGN-03, DESIGN-04, DESIGN-12, DESIGN-15)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387, 32a8a87e
tests: make test, ui, rivals_core, rivals_presets, host_pause_rivals
switch:
signature:
docs:
related:
---

## Report
1. DESIGN-02 (`rivals.cpp:1339,2294`, `settings.cpp:365`): mid-stage Rivals config mutates 26 `Scope::Session` settings and calls `rel.reset()` wiping cross-stage diplomacy.
2. DESIGN-03 (`settings.cpp:205,350`): tweaking 1 unrelated lobby setting after previewing `All rivals` writes all 26 Rivals settings onto an opened Together save.
3. DESIGN-04 (`settings_core.h:215,488`): `All rivals` sets `adventure.shared = 0`, breaking co-op Galactic Adventures.
4. DESIGN-12 (`coop_ui.cpp:2786,2896`): `creature.pack_heal` stays clickable during Rivals while masked to `Off`.
5. DESIGN-15 (`coop_ui.cpp:1209`, `rivals.cpp:1339`): Custom mixed Rivals shows false `Settings (26)` and toggling all 5 stages individually skips preset.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Lock active/past stages & `Scope::Session` preset writes once `started()` and only clear `rel` when `!any_rivals()`; track `g_pending_key[kCount]` per setting; keep `adventure.shared = 1` (`off_in_rivals = false`) in Rivals; disable `off_in_rivals` live controls during active Rivals stages; base `active_setting_default` on `AllRivals` preset and apply preset when all 5 stages match.

## Verification
- no-fail-run: code/unit-verified mid-stage UI lock & diplomacy preservation, per-key lobby overrides, `adventure.shared=1` in Rivals, `off_in_rivals` UI lock, and Custom Rivals badge (`DESIGN-02..04,12,15`) covered in `tests/rivals_tests.cpp`, `tests/text_tests.cpp`, `tests/validate_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `ui` (`20261211-013529`), `host_pause_rivals` (`20261211-014143`), `rivals_presets` (`20261211-014940`), `rivals_core` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387, 32a8a87e) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
