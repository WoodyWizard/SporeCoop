---
id: BUG-2128
title: Space: the first spice pickup after a reload can be lost on an unchanged snapshot
status: open
kind: desync
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1039, BUG-0822
---

## Report
A pickup can be undone when the first host update in a new world epoch looks identical to the previous one. This requires an ongoing session.

## Root cause
The host restarts scanning but retains g_sent and g_last_send across epochs at space_planets.cpp:165-194. The guest clears g_gc at lines 338-348 and has no baseline for deductions until the first fresh snapshot.

## Fix
Implemented on branch `cq/w1-space-a2-c1` (switch `space.colony_spice_reconcile`):
- Extracted portable `spaceplanets_logic::HostSpiceState` and `spaceplanets_logic::GuestSpiceState` into `mods/coop/space_rivals_logic.h` and wired `mods/coop/space_planets.cpp` to them.
- Host invalidates `sent`, `baseline_peers`, and `last_send` on every new world epoch or Rivals->Allies return, forcing a complete first baseline immediately. Host also tracks `baseline_peers` (with `PLAYER_STATE` leave cleanup and `peer_mode == modes::kSpace` gating) to unicast a complete first baseline to any joining, reconnecting, or reloading guest even when amounts match the last transmission.
- Guest seeds each colony's starting values on the first Space tick of a new epoch (keeping `BUG-1039` prior-world clear intact) and accumulates locally observed deductions (`pre_taken`) until that colony's first host baseline arrives. Reconciliation sends `min(pre_taken, max(0, hv - cur))` once, handling already-reflected pickups, out-of-order and repeated multipart snapshots, missing baselines, and reconnects without double-charging.

## Verification
- Baseline FAIL reproduced in `tests/space_tests.cpp` (`fix_on=false`): reload after 1 s with 3 cities and 12 spice in the first, collecting 10 before first host update emitted 0 `K_SPICE_TAKEN` and reverted both sides to 12.0 on unchanged world (while changed-neighbor control converged to 2.0).
- Post-fix PASS in `tests/space_tests.cpp` (ASan+UBSan): unchanged reload, changed-neighbor control, delayed baseline, late join / guest reload unicast baseline, already-reflected pickup, out-of-order/repeated multipart snapshots, missing baseline, reconnect without double-charging, second pickup, and `BUG-1039` Rivals->Allies preservation all pass.
- Extended `tools/tests/coop_space_colony_spice.py` with `--case reload_pickup` (pending live lab execution in Wave 2).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented C1 epoch baseline invalidation and pre-baseline pickup reconciliation on `cq/w1-space-a2-c1`; unit FAIL->PASS verified, awaiting live lab run to close.
