---
id: BUG-1954
title: Armada Land can take the crew to another planet of the same star
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Deferred Space page button audit after BUG-1814, BUG-1881 and BUG-1920
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 51bc3001
tests: space_buttons
switch: space.armada_land
signature:
docs:
related: BUG-1881, BUG-1902, BUG-1951
---

## Report
The Armada row offered Land at a different planet in the same system. A player
could also click Land at the right colony and change the destination before the
queued action ran.

## Root cause
The row checked the star and system view only. The game's landing routine uses
the ship's active planet. A valid landing site can still be the wrong colony.

## Fix
Compare the active PlanetID with the contract colony when drawing the button and
again before invoking the game's landing routine. Keep the existing arrival and
landability checks.

## Verification
- FAIL in out/lab/20261219-135240. With space.armada_land off a second colony in the home
  system displayed Land at the original planet.
- PASS in out/lab/20261219-135243. No Land button was offered at the unrelated planet.
- ASan/UBSan replay of the Space page with simulated planet selection in
  out/dec19c/space/before.log and after.log rejected even a queued click after a
  change of planet, while the valid target still received the landing call.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
