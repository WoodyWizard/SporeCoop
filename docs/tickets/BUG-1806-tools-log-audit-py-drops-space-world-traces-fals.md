---
id: BUG-1806
title: "Tools: log_audit.py drops Space world=- traces (false Loading stage mismatch), flags planet-load memory delta as leak, and miscounts Tribe NPC spawn logs"
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (05/06/09/10)
role: both
versions: 0.8.8
fixed_in: 0.8.8.1
branch: main
commits: 2f5f784b
tests: make test, mcp_selftest
switch:
signature:
docs:
related:
---

## Report
During the v0.8.8 overnight playtest marathon, `tools/log_audit.py` produced three classes of false-positive flags:
1. Space runs (`09-space-together`, `10-space-rivals`): falsely flagged P0 `Peers ended in different stages: {'guest1': 'Loading', 'host': 'Space'}` when guests ended in Space galaxy view (`world=-`).
2. `05-tribe-together` / `09-space-together`: falsely flagged initial ~380 MB planet texture load as a steady-state memory leak.
3. `05-tribe-together` / `06-tribe-rivals-editors`: counted benign `[INF] tribe: the host's NPC tribe ... is not in this game: made it` creation logs under `skipped_models`.

## Root cause
1. `RE_TRACE` required `world=([0-9A-Fa-f]{8})\b`, skipping every Space galaxy-view trace (`world=-`) so `last_stage` froze on the last transient `Loading` trace.
2. `steady_base` used `samples[1][0]` (which can still be mid-load before planet textures finish settling at `samples[2..3]`).
3. `RE_SKIPPED_MODEL` matched `is not in this game` without excluding `: made it`.

## Fix
1. Updated `RE_TRACE` in `tools/log_audit.py` to match `world=([0-9A-Fa-f]{8}|-)(?=\s|$)` and excluded `'-'` from cross-peer world-ID mismatch comparison.
2. Updated `steady_base` selection to use `samples[3]` when `len(samples) >= 6` (and `samples[2]` when `len(samples) == 5`) so steady-state compares post-load plateau.
3. Excluded `: made it` from `skipped_models`.
4. Added regression assertions in `tools/tests/mcp_selftest.py`.

## Verification
- FAIL run: no-fail-run: deterministic offline log parser defect observed on overnight v0.8.8 logs (`out/ai-playtest/overnight-0.8.8-20261211-025418`).
- PASS run: `python3 tools/tests/mcp_selftest.py` (ALL OK, verifying `Space world=-`, 6-sample boot+load plateau, and Tribe NPC `: made it` handling with `total_flags == 0`) and `make test` (10/10 PASS).

## History
- 2026-12-11: Filed from forensic audit of v0.8.8 overnight marathon.
- 2026-12-11: Fixed in `2f5f784b`, verified in `mcp_selftest.py` and `make test`.
