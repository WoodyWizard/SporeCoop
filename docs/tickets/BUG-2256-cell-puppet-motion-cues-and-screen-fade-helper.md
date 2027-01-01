---
id: BUG-2256
title: Cell puppets lack velocity/prev_pos motion cues for flagella/cilia and export screen_faded_or_transitioning
status: fixed
kind: bug
stage: Cell
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-cell
commits: 2c7ed96a
tests: tests/cell_tests.cpp
switch: cell.puppet_motion_anim
signature: "cell_move zeroes prev_pos=pos on partner puppets; missing Cell screen-fade overlay helper"
docs:
related: BUG-0519, BUG-1693
---

## Report
Two Cell visual polish issues were identified in the playthrough audit (W1A-23 and W1A-36):
1. Remote partner Cell puppets glided across the tide pool without driving procedural flagella, cilia, or body-bend animations because their velocity, previous position, and thrust cues were zeroed each frame.
2. Cell stage needed an exported `cellsync::screen_faded_or_transitioning()` helper so world-space overlays can be suppressed during Cell death fades (`cCellUI+0x936`), mating/egg/evolve cutscenes (`+0x17C`, `+0x1B0 in {0x29, 0x2E, 0x41, 0x42}`), and post-respawn hatch fades.

## Root cause
1. `modes::cell_move` always overwrote `prev_pos (+0x84) = pos`, and `cell_drive` / `h_SimUpdate` in `mods/coop/modes.cpp` never wrote interpolated velocity to `+0x90`, frame-lagged `prev_pos` to `+0x84`, or smoothed thrust/acceleration to `+0x1C4`, leaving all procedural motion cues zero when `cCellGFX` rendered puppets.
2. `cellsync` had no exported predicate aggregating `cCellUI+0x936`, avatar death/cinematic lock flags, transition animations, and hatch fade timing.

## Fix
- Added `cell_logic::compute_puppet_motion_cues`, `cell_logic::is_transition_anim`, and `cell_logic::cell_screen_faded_or_transitioning` in `mods/coop/cell_logic.h`.
- Registered `COOP_FIX("cell.puppet_motion_anim", "BUG-2256", ...)` in `mods/coop/modes.cpp`: preserves clamped finite interpolated velocity (`+0x90`), sets `prev_pos = pos - vel * clamped_dt` (`+0x84`, clamped step to prevent teleport spikes), and writes a smoothed thrust/acceleration estimate (`+0x1C4`) in `cell_drive` and `h_SimUpdate` while keeping soft-body particles anchored cleanly to exact `pose.pos` / `pose.rot`.
- Implemented and exported `bool cellsync::screen_faded_or_transitioning()` in `mods/coop/cellsync.h` and `mods/coop/cellsync.cpp`, with `LIFECYCLE_STATE`-tracked `g_hatch_fade_until` set on in-Cell respawn and timeout hatch.
- Added unit tests in `tests/cell_tests.cpp`.

## Verification
- no-fail-run: live Wine lab run deferred to lead agent post-merge; unit tests verify OFF-path failure (`compute_puppet_motion_cues(..., false)` leaves `vel == 0`, `prev_pos == pos`, `accel == 0`) and ON-path PASS for swimming motion cues, spike clamping, and `cell_screen_faded_or_transitioning`.
- Unit PASS: `cell_tests` under ASan/UBSan and `dep_cycles` (`modes.cpp -> cellsync.cpp` absent) (`make test`).

## History
- 2026-12-31: opened from playthrough audit (W1A-23, W1A-36).
- 2026-12-31: fixed in `2c7ed96a` on branch `fix-0817-cell`.
- 2026-12-31: released in 0.8.17.
