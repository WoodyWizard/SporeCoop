---
id: BUG-1772
title: "Creature Stage: Social K_ACT lock/prompt bypass (EARLY-05), Together migration 4x DNA & steal (EARLY-06), Rivals kSkAssign nest revert (EARLY-07), Editor away parts loss (EARLY-09), Guest egg relation bypass (EARLY-16)"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (EARLY-05, EARLY-06, EARLY-07, EARLY-09, EARLY-16)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, creature, team, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related:
---

## Report
1. EARLY-05 (`social.cpp:1590-1676`): `K_ACT` without active `g_games` entry falls into promptless fallback bypassing Host native social lock, 3-4p Guest mutex, and prompt matching.
2. EARLY-06 (`nest.cpp:878`, `dna.cpp:162`): Relayed `kKindMigrate` runs `o_JoinNestHerd` on all peers awarding up to 4x (+200) DNA and lacks `actor::Scope(0)` on Host.
3. EARLY-07 (`creature_rivals.cpp:2815-2820`): Host `kSkAssign` confirming Guest's migrated nest compares against old `last_host_assign_pos`, calling `restore_nest_herd` on the new nest and breaking save-strip.
4. EARLY-09 (`parts.cpp:306,584`): Host drops `kKindFound` while in Creature Editor and Guest exhausts 5 retries (15s), permanently losing looted parts.
5. EARLY-16 (`nest.cpp:763`): Host `on_eat` only calls `SetState(4)` without firing `ApplyEvent(7)`, giving Guests zero diplomatic penalty for eating wild eggs.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Enforce Host/3-4p lock & prompt requirement in `social.cpp:host_act`; wrap relayed `o_JoinNestHerd` with `actor::Scope(0)` and drop duplicate migration DNA via `nest::in_relayed_migrate()`; compare `host_pos` against `nest_pos` in `kSkAssign`; queue `kKindFound` during Host Editor and pause retries while `host_away()`; apply egg-eat relation event in `nest::on_eat`.

## Verification
- no-fail-run: code/unit-verified audit fixes (`EARLY-05..07,09,16`) across social, nest, parts, and Creature Rivals.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `creature`, `team` (`20261211-013529`), `rivals_creature`, `rivals_editor_drama` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
