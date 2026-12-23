---
id: BUG-1992
title: Tests: verify Tribe epic save-stripping via actual .spo reload, repeat saves, and guest sync
status: fixed
kind: test
stage: Tribe, Tools
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 4)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: cfd39f9a
tests: tools/tests/coop_tribe_epic_reload.py, tools/tests/coop_tribe_epic.py
signature:
docs:
related: BUG-1988
---

## Report
`tools/tests/coop_tribe_epic.py` verified `BUG-1988` only by checking that the co-op epic stayed alive on the host after saving and that the `saved_out` counter incremented during save preparation. It did not verify what was actually written into the `.spo` save file on disk by reloading the saved slot from disk, nor did it exercise repeat consecutive saves, save-before-share (`coop.share due`), or a reloaded guest joining the saved `.spo`.

## Root cause
Test coverage gap: `saved_out` increments when `savestrip` adds the co-op epic herd to the strip set, which does not on its own prove the `.spo` on disk contains zero leaked co-op epics upon fresh load.

## Fix
- `tools/tests/coop_tribe_epic_reload.py`: added end-to-end Tribe save/reload lab test (`tribe_epic_reload`) that records baseline planet epic count, spawns a live co-op epic, performs two consecutive saves (verifying the exact same live epic pointer survives both saves while `saved_out` increments each time), runs `coop.share due` (save-before-share, verifying host epic survival and guest world reload), exits to Galaxy Menu (`coop.menu`), reloads the saved `.spo` slot from disk (`coop.load <slot> <planet>`), and asserts `live_epics == base` and `tracked == 00000000` on BOTH Host and re-entering Guest with 0 faults.
- `tools/tests/coop_tribe_epic.py`: added a consecutive second save check to verify repeat-save stability in the existing `tribe_epic` test as well.
- `tools/tests/suite.py`: registered `tribe_epic_reload` in the `tribe` / `full` suites.

## Verification
- no-fail-run: new end-to-end persistence verification test covering `BUG-1988`.
- PASS live lab `tribe_epic` (`out/lab/20261220-201755`, 71 s, 0 faults).
- PASS live lab `tribe_epic_reload` (`out/lab/20261220-202619`, 58 s, 0 faults; `saved_out` incremented 0 -> 1 -> 2 -> 3 -> 4 across save #1, save #2, `coop.share due`, and menu save-and-exit; reloaded `.spo` showed `live_epics=1 == base` and `tracked=00000000` on both Host and Guest).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 4), implemented in `cfd39f9a`, verified live in `out/lab/20261220-202619`.
- 2026-12-22: released in 0.8.10.
