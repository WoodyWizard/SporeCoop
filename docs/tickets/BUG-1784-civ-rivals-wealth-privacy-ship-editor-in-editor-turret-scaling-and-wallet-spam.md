---
id: BUG-1784
title: "Civ Rivals Privacy, Transitions & Scaling: Enemy $wealth leaked in F9 & SK_ASSIGN (CIV-12), Civ->Space ship editor skipped if Guest editing (CIV-13), turret FF/Governor/Party scaling missing (CIV-19), Rivals K_ASK spam (CIV-20)"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CIV-12, CIV-13, CIV-19, CIV-20)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190, 2810c387
tests: make test, civ_coop, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related:
---

## Report
1. CIV-12 (`civ_rivals.cpp:1775,4227`): exact enemy `$wealth` broadcast in `SK_ASSIGN` and shown in F9 UI to non-allies.
2. CIV-13 (`ship_editor_logic.h:67`): `on_vote_end` requires `mode == kCiv`, permanently skipping Spaceship Editor if Guest is in an Editor/Loading.
3. CIV-19 (`civ.cpp:2854`): `h_TTakeDamage` omits Together FF gate, Military Governor bonus, and 3-4p Party Difficulty scaling.
4. CIV-20 (`civ_wallet.cpp:95`): `guest_runs()` omits `!civ_rivals::active()`, spamming rejected `K_ASK` every 5s in Civ Rivals.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Mask enemy `wealth` on wire and F9 UI for non-allies; accept `kEditor`/`kEdit`/`kLoad` in `ship_editor::on_vote_end`; apply `ff_damage_gate`, Governor bonus, and `party::hit` in `h_TTakeDamage`; add `&& !civ_rivals::active()` to `civ_wallet::guest_runs()`.

## Verification
- no-fail-run: code/unit-verified Civ wealth privacy, ship editor handoff, turret FF, and `K_ASK` fixes (`CIV-12,13,19,20`) covered in `tests/civ_tests.cpp` & `tests/rivals_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `civ_coop` (`20261211-013529`), `rivals_civ` (`20261211-014940`), `rivals_civ_spec_sw` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190, 2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
