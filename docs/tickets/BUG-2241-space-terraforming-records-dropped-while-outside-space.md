---
id: BUG-2241
title: Space terraforming records dropped when receiver is outside Space
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Live lab run 20261229-233037 (space_terra_late)
role: host,guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: cf0a7ab7
tests: tests/space_tests.cpp, space_terra_late
signature: "defer_world_op drops K_TERRA_REC and off-planet K_PLACE_OBJECT while !in_space()"
docs:
related: BUG-0883, BUG-1042, BUG-1155, BUG-2199
---

## Report
When a partner sends `K_TERRA_REC` while the receiving player is outside Space (for example, in an editor or under `coop.space away 1`), the terraforming values are silently dropped instead of being retained in `g_terra_pending` (and `g_terra_kept` on the host) and applied on return to Space. Caught live in `out/lab/20261229-233037` (`space_terra_late`: `FAIL 1. the guest's record takes the values sent while it was outside Space`, with `guest: terra_rec_got=1` counting only Part 3's in-Space replay).

## Root cause
- Commit `65ce124b` (Pass 3 SGA-09) wrapped `K_TERRA_REC` in `mods/coop/space_msg_world.cpp` inside `defer_world_op([place, v]() { on_terra_rec(place, v.data()); })` to keep `cPlanetRecord` mutations out of `Present()`.
- However, `flush_deferred_world_ops()` in `mods/coop/spacecoop.cpp` drains and discards `g_deferred_world_ops` whenever `!in_space()`.
- As a result, `on_terra_rec()` never ran while `!in_space()`, skipping `terra_keep()`, `g_terra_rec_got`, `g_terra_rec_skipped`, and `g_terra_pending` (breaking `BUG-1155`). The same `!in_space()` discard also affected off-planet `K_PLACE_OBJECT` (`PO_UBER_TURRET` and `PO_BUILDING`) in `space_msg_world.cpp`.

## Fix
- Added pure intake classifier `spacelogic::classify_terra_rec_intake` (`TerraRecIntake`) in `mods/coop/space_logic.h`.
- Updated `case K_TERRA_REC` in `mods/coop/space_msg_world.cpp` to invoke `on_terra_rec(msg.place, msg.v)` directly so pure C++ validation, `g_terra_rec_got`, host `terra_keep()`, and `!in_space()` pending queuing (`g_terra_pending`) execute safely without any Spore engine calls inside `Present()`.
- For in-Space receipts (`DeferApplyInSpace`), staged `(planet_place, TerraVals)` in a bounded `g_terra_rx_deferred` vector drained by `flush_deferred_world_ops()` via `drain_deferred_terra_recs(in_space_now)`: if the player leaves Space before the drain runs, entries are moved into `g_terra_pending` instead of being discarded. Cleared on session end, world change, and epoch change.
- Added an early `!in_space() && g_terra_rec_checked_fix` guard at the top of `apply_terra_rec()`.
- In `mods/coop/space_msg_world.cpp`, queued off-planet `PO_UBER_TURRET` and `PO_BUILDING` directly into `queue_pending_place_obj()` when `!in_space()`.
- Added unit tests in `tests/space_tests.cpp`.
- switch: `space.terra_rec_late` (`BUG-1155`) and `space.terra_rec_checked` (`BUG-1042`); `SPORE_FIX_OFF=space.terra_rec_late` continues to skip away records and omit `terra_keep()` / `g_terra_pending`.

## Verification
- FAIL before fix: `out/lab/20261229-233037` (`space_terra_late` FAIL: guest record of `01460035` stayed `(0.0, 0.45, -1.0)` instead of `(0.27, 0.71, 0.33)`, `guest: terra_rec_got=1 terra_pended=0`).
- PASS unit check: `tests/space_tests.cpp` (ASan+UBSan), `unit-symbols`, `msg_manifest.py check`.
- PASS live lab: `out/lab/20261229-235606` (`space_terra_late` OK 43 s, `guest: terra_rec_got=2 terra_rec_set=2 terra_rec_skipped=1 terra_pended=1 terra_pend_applied=1`, 0 faults, 0 log gates).

## History
- 2026-12-29: opened from live lab run `20261229-233037` (`space_terra_late`).
- 2026-12-29: fixed intake and deferred-drain away retention in `cf0a7ab7` and verified live in `out/lab/20261229-235606`.
- 2026-12-30: released in 0.8.16.
