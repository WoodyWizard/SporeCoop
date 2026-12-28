---
id: BUG-2128
title: Space: the first spice pickup after a reload can be lost on an unchanged snapshot
status: fixed
kind: desync
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 4eceee2e 7bd2bed1
tests: tests/space_tests.cpp, space_spice_cap, space_spice_rivals, space_spice_away, space_spice_mirror, tools/tests/coop_space_colony_spice.py
switch: space.colony_spice_reconcile
signature:
docs:
related: BUG-1039, BUG-0822
---

## Report
A pickup can be undone when the first host update in a new world epoch looks identical to the previous one. This requires an ongoing session.

## Root cause
The host restarts scanning but retains g_sent and g_last_send across epochs at space_planets.cpp:165-194. The guest clears g_gc at lines 338-348 and has no baseline for deductions until the first fresh snapshot.

## Fix
Implemented on `cq/w1-space-a2-c1` (`4eceee2e`, switch `space.colony_spice_reconcile`) and integrated onto `fix/coop-quality`:
- Extracted portable `spaceplanets_logic::HostSpiceState` and `spaceplanets_logic::GuestSpiceState` into `mods/coop/space_rivals_logic.h` and wired `mods/coop/space_planets.cpp` to them.
- Host invalidates `sent`, `baseline_peers`, and `last_send` on every new world epoch or Rivals->Allies return, forcing a complete first baseline immediately. Host also tracks `baseline_peers` (with `PLAYER_STATE` leave cleanup and `peer_mode == modes::kSpace` gating) to unicast a complete first baseline to any joining, reconnecting, or reloading guest even when amounts match the last transmission.
- Guest seeds each colony's starting values on the first Space tick of a new epoch (keeping `BUG-1039` prior-world clear intact) and accumulates locally observed deductions (`pre_taken`) until that colony's first host baseline arrives. Reconciliation sends `min(pre_taken, max(0, hv - cur))` once, handling already-reflected pickups, out-of-order and repeated multipart snapshots, missing baselines, and reconnects without double-charging.

## Verification
- Unit FAIL-before: reproduced in `tests/space_tests.cpp` (`fix_on=false`): reload after 1 s with 3 cities and 12 spice in the first, collecting 10 before first host update emitted 0 `K_SPICE_TAKEN` and reverted both sides to 12.0 on unchanged world (while changed-neighbor control converged to 2.0).
- Unit PASS-after: `tests/space_tests.cpp` (ASan+UBSan): unchanged reload, changed-neighbor control, delayed baseline, late join / guest reload unicast baseline, already-reflected pickup, out-of-order/repeated multipart snapshots, missing baseline, reconnect without double-charging, second pickup, and `BUG-1039` Rivals->Allies preservation all pass.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_spice_cap`, `space_spice_rivals`, `space_spice_away`, and `space_spice_mirror` PASSED.
  - Live standalone Wine run on `2902ce7f` (lane 3): `tools/tests/coop_space_colony_spice.py --case reload_pickup` PASSED (36.0 -> 0.1 host/guest convergence across reload, 0 faults).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented C1 epoch baseline invalidation and pre-baseline pickup reconciliation on `cq/w1-space-a2-c1` (`4eceee2e`); unit FAIL->PASS verified.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`) and standalone Wine `--case reload_pickup` PASS on `2902ce7f`.
- 2026-12-28: released in 0.8.15.
