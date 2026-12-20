---
id: BUG-1905
title: Armada and planet commands query a suspended Space world
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Cross-check of BUG-1881, BUG-0695 and BUG-0227
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: cbc1b47b
tests: space_reward_away, space_armada_return
switch: none (native lifetime guards)
signature:
docs:
related: BUG-0227, BUG-0695, BUG-1881
---

## Report
A paused Space world was still accessible through active planet and landing queries.
The Armada host also queried the native Space context while ticking the contract off-planet.
The test exposed stale access with the away hook. It did not cause a crash.

## Root cause
The contract clock is intentionally active during an editor visit. Checking the host's place
after looking up the ship and context was too late. The command handler also queried the ship
and planet before testing the mode. Native objects may be torn down during a real transition.

## Fix
Require an active Space mode on the target planet before native wave readiness checks.
Keep the clock, delegation and away results active. Gate the affected commands and planet
helpers before lookup. Require the landing symbols, a readable ship and a positive landing check.

## Verification
- FAIL in out/lab/20261219-122603. With the away hook active, the original commands still
  read the star, planet and landing state and queried the planet list.
- PASS in out/lab/20261219-122748. All four queries refused access while away and the
  landing check worked on return. The Armada landing, departure, wave resume and return
  scenario passed. No engine faults were reported.

## History
- 2026-12-19: opened, corrected in cbc1b47b and verified.
- 2026-12-19: released in 0.8.9.
