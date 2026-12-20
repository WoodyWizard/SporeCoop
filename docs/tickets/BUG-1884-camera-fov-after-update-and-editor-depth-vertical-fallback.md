---
id: BUG-1884
title: Camera & Editor: Ctrl+Scroll FOV widening restored before frame draw and editor depth drag stalls facing camera
status: fixed
kind: bug
stage: Creature, Editor
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, fov_third_person, fov_update_off, editor_depth
signature:
docs:
related: BUG-0866, BUG-0871
---

## Report
Two Creature/Editor QoL defects remained in v0.8.8.7:
1. Third-person wide FOV (`Ctrl+Scroll`, `BUG-0866`) applied `SetViewWindow` only inside `cViewer::BeginUpdate..EndUpdate` and restored the stock window in `EndUpdate`, so the widened projection was not held live across culling/render passes outside `BeginUpdate` and could fail to visibly widen drawn frames.
2. The Creature editor depth cube (`BUG-0871`) stalled when a part's skin normal pointed nearly straight toward the camera (projected screen axis < 3 px), leaving users unable to drag the part in depth without rotating the camera.

## Root cause
1. `fov.cpp` applied the widened view window only inside `BeginUpdate`/`EndUpdate` rather than right after `App::cCameraManager::Update` (`0x007C6440`), and `test_view.cpp` owned the sole hook on `0x007C6440`.
2. `editor_depth.cpp` / `editor_depth_logic.h` had no vertical drag fallback when the projected screen axis collapsed below 3 px.

## Fix
- `mods/coop/test_view.h` (new), `mods/coop/test_view.cpp`, `mods/coop/fov.h`, `mods/coop/fov.cpp`: shared a single `App::cCameraManager::Update` (`0x007C6440`) hook via `testview::ensure_camera_update_hook()`; moved FOV widening to `fov::after_camera_update` with exact stock restore in `fov::before_camera_update` (`COOP_FIX("creature.fov_update", "BUG-1884")`), keeping the live camera `viewWindow` widened across culling, rendering, and native `GetCameraToPoint` picking rays.
- `mods/coop/editor_depth_logic.h`, `mods/coop/editor_depth.cpp`, `tests/npc_tests.cpp`: added `0.05f` axis step and vertical drag fallback when projected axis length < 3 px (`COOP_FIX("editor.depth_axis", "BUG-1884")`) plus unit test `test_editor_depth_drag_axis()`.
- `tools/tests/coop_fov.py`, `tools/tests/suite.py`, `tools/labimpact.py`: verified live `cam['vw']` stays widened outside `BeginUpdate`, added `fov_update_off` twin, updated `fov_pick_ray_off`, and classified `mods/coop/test_view.*`.

## Verification
- FAIL twin `SPORE_FIX_OFF=creature.fov_update` (`fov_update_off`, `out/lab/20261218-213134`): `FAIL live camera viewWindow stayed widened outside BeginUpdate (cam.vw=(0.546, 0.41), expected~(0.810, 0.608))` (proving the legacy path fails to keep the live camera widened).
- PASS `make all test-win`, `make test` (including `test_editor_depth_drag_axis`), `binary_truth_check.py`, and `SPORE-lab` `fov_third_person` (28 s, 0 faults) and `editor_depth` (103 s, 0 faults) (`out/lab/20261218-213100`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests, live FAIL twin, and live `SPORE-lab` PASS runs.
- 2026-12-19: released in 0.8.9.
