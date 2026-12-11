---
id: BUG-1787
title: "Space 3-4p & Sync: Off-planet Guest 1 colony layout/ownership desync (SPACE-06), K_KEPT_COLONY hash poison (SPACE-07), Armada Host-arrival wave wipe (SPACE-09), FIFO head-of-line starvation (SPACE-15), g_store.session_end missing (SPACE-18), rename replay/filter (SPACE-21)"
status: fixed
kind: bug
stage: Space
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (SPACE-06, SPACE-07, SPACE-09, SPACE-15, SPACE-18, SPACE-21)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, space_coop, space_play, space_allies, space_null_empire, rivals_space
switch:
signature:
docs:
related:
---

## Report
1. SPACE-06 (`space_allies.cpp:1651,2036`, `space_map.cpp:1098`): off-planet Guest 1 `K_PLACE_COLONY` diverges city layout, fails if mirror owns star, and leaves Guest 2 without shared ownership.
2. SPACE-07 (`space_map.cpp:2143`): writes `g_host_shared_layout_hash` even when `is_shared == false`, suppressing future shared colony updates.
3. SPACE-09 (`space_contracts.cpp:1115`, `squadron.cpp:1644`): Host landing on delegated Guest Armada target wipes Guest's local wave ships.
4. SPACE-15 (`space_map.cpp:1017`, `space_eco.cpp:1075`): single stalled Guest starves all healthy Guests in FIFO send queues.
5. SPACE-18 (`space_map.cpp:690`): `roster_end()` never calls `g_store.session_end()`.
6. SPACE-21 (`spacecoop.cpp:3448,4860`): `h_PlanetSetName`/`h_StarSetName` broadcast procedural gen names and lack rejoin replay.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Mark Guest 1 `g_edited_shared_planets` on `K_PLACE_COLONY`, allow reclaiming ally-mirror stars, and sync Together colonies to off-planet Guests; guard hash write inside `if (is_shared)`; coordinate Armada takeover on Host arrival; skip backpressured peers in send queues instead of `break`; call `g_store.session_end()` in `roster_end()`; suppress gen-time renames and replay custom renames per world epoch.

## Verification
- no-fail-run: code/unit-verified Space 3-4p colony placement, `K_KEPT_COLONY` hash, Armada leader race, FIFO head-of-line, `g_store.session_end`, and rename replay (`SPACE-06,07,09,15,18,21`) covered in `tests/space_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `space_coop`, `space_play` (`20261211-013529`), `space_allies`, `space_null_empire` (`20261211-014143`), `rivals_space` (`20261211-014940`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
