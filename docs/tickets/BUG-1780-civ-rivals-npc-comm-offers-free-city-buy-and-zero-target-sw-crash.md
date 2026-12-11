---
id: BUG-1780
title: "Civ Critical: Empty g_pending_npc_offers breaking all 4 Rivals NPC Comm Offers (CIV-01), double-sent $0 free Guest City-Buy (CIV-02), and (0,0,0) targeted Superweapon crash (CIV-03)"
status: fixed
kind: crash
stage: Civ
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CIV-01, CIV-02, CIV-03)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190, 32a8a87e
tests: make test, civ_coop, rivals_civ, rivals_civ_spec_sw, civ_sw_vote
switch:
signature:
docs:
related:
---

## Report
1. CIV-01 (`civ_rivals.cpp:342,2240,2333`): `g_pending_npc_offers` is never populated anywhere, rejecting all 4 NPC comm offers and genuine surrenders for Guests.
2. CIV-02 (`civ_rivals.cpp:2519-2544`, `civ_host.cpp:1726-1751`): Guest City-Buy sends both `CMD_BUYCITY` and `kSkCommAction`, emits a false refusal notice, and grants the city for $0 during cinematic capture.
3. CIV-03 (`civ.cpp:3153,3241`, `civ_shots.cpp:134`): targeted superweapons (esp. type 4) at `(0,0,0)` crash Spore in `cPlanetModel::GetNearestCity+0x1B7`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Validate NPC comm offers against live NPC state/relations + cooldown (and record incoming offers when seen); skip duplicate `kSkCommAction` for accepted City-Buy and charge `host_spend_civ_money` when capture starts; reject near-zero target vectors `< 1.0f` for targeted superweapon types.

## Verification
- no-fail-run: code/ABI/unit-verified Civ Rivals NPC comm offers, City-Buy double-send, and `(0,0,0)` superweapon crash fixes (`CIV-01..03`) covered in `tests/civ_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `civ_coop` (`20261211-013529`), `rivals_civ` (`20261211-014940`), `rivals_civ_spec_sw`, `civ_sw_vote` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190, 32a8a87e) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
