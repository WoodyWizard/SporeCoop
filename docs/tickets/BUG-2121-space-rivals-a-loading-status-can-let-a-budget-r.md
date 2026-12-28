---
id: BUG-2121
title: Space Rivals: a loading status can let a budget response reach the wrong save
status: fixed
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: e13516ac fbefeedc 7bd2bed1 2902ce7f
tests: tests/validate_tests.cpp, tests/space_rivals_tests.cpp, space_own_rivals, space_own_save, space_rival_away
switch: space.rival_own_save
signature:
docs:
related: BUG-1483, BUG-0709
---

## Report
A guest in a known different Space save can apply co-op money if the last advertised host mode is Load and the host resumes Space before its next state transmission. This window is separate from the fixed editor case.

## Root cause
The guest guard treats Load as no mismatch (host_world.h:84). The host may already have resumed Rivals when it receives K_ASK (space_ext.cpp:172, space_rivalry.cpp:1008). Its K_SET can precede the next periodic position and mode update (coop.cpp:1397-1426).

## Fix
Implemented on `cq/w1-space-a2-c1` (`e13516ac`) and integrated onto `fix/coop-quality` (with legacy Space Rivals reload preset fix `fbefeedc`):
- Added a tri-state Space world decision (`host_world::SpaceWorld::Same`, `Other`, `Unresolved`) and `host_world::SpaceWorldTracker` in `mods/coop/host_world.h`, retaining confirmed save-mismatch evidence across `kLoad` transitions and keeping `host_world::space_other()` true across `kLoad` when both saves are known and unequal.
- Wired `guest_space_other()`, `own_world::space_other()`, and `own_world::space_world()` in `mods/coop/coop.cpp` with `LIFECYCLE_STATE("coop.space_world", kSession | kWorld)` reset.
- Added `spacerivals::GuestWalletWorldPolicy` in `mods/coop/space_rivals_logic.h` and applied it in `mods/coop/space_rivalry.cpp` at request (`K_ASK`), response (`K_SET`), budget reporting (`K_MONEY`), and deferred execution (`apply_pending_money_task`, `apply_pending_money`). Stale queued responses are discarded on `Other` or `Unresolved`, and a fresh `K_ASK` is requested immediately once positive `Same` evidence returns.
- Preserved initial joins (`WELCOME` match), same-world editors/adventures, legitimate slot changes, old-peer safety (`host_save == 0` stays `Unresolved`), and the `space.rival_own_save` twin switch.

## Verification
- Unit FAIL-before: reproduced in `tests/validate_tests.cpp` (`host_world::space_other(true, kSpace, 222, true, kLoad, 111)` returned `false`, EXIT=1).
- Unit PASS-after: `tests/validate_tests.cpp`, `tests/space_rivals_tests.cpp`, and `tests/rivals_tests.cpp` (ASan+UBSan): distinct saves keep 100000 across `kLoad` at 16, 32, and 60 ms in both packet orders; shared-world control and legitimate slot change 111->222 apply 58234 once Host confirms Space; repeated Load, GA (`kScenario`), deferred flush discard, old peer, and reconnect all verified.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_rival_away` PASSED.
  - `out/lab/20261228-021924`: `space_own_save` PASSED.
  - `out/lab/20261228-023946`: `space_own_rivals` PASSED (including the live Host `kEdit -> kLoad -> kSpace` roundtrip check).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented tri-state `SpaceWorld` and `GuestWalletWorldPolicy` on `cq/w1-space-a2-c1` (`e13516ac`); unit FAIL->PASS verified.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`, `out/lab/20261228-023946`).
- 2026-12-28: released in 0.8.15.
