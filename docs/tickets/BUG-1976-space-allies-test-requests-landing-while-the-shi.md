---
id: BUG-1976
title: Space: allies test requests landing while the ship is still approaching the colony
status: fixed
kind: test
stage: Space
reported: 2026-12-19
source: Live follow-up to BUG-0197, BUG-1881 and BUG-1902
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2e06ef96, 64b89bc0, b6beca4c
tests: space_allies
switch: none (test navigation only)
signature:
docs:
related: BUG-0197, BUG-1881, BUG-1902
---

## Report
The allied colony test reached the right planet but could not land. City and raid checks then failed while the guest was still in system view.

## Root cause
Three test-navigation gaps in `coop_space_allies.py` and `coop_space_map.py`:
1. The active planet changed before the ship finished its approach, so `coop.space land` was rejected before arrival.
2. `land_on()` only searched `P`-prefixed targets, whereas tech-5 colonies are reported with a `C` prefix.
3. `land_on()` did not wait for system-entry arrival cinematics (`cinematic 0` / ship cinematic completion) before issuing `coop.space land`, causing `"no active planet / the ship is not flying"`.

## Fix
- `tools/tests/coop_space_allies.py` (`2e06ef96`): switched to shared `land_on()` helper and confirmed the expected planet after landing.
- `tools/tests/coop_space_map.py` (`64b89bc0`, `b6beca4c`): matched both `C` (colony) and `P` (planet) prefixes, waited for `arrived 1`, `can_land 1`, `cinematic 0`, and non-null active planet, dismissed arrival captions if needed, and retried `coop.space land` cleanly across brief ship arrival cinematics.

## Verification
- FAIL in `out/lab/20261219-144213`, `out/lab/20261219-145617`, and `out/lab/20261219-182653` before all three landing readiness conditions were handled.
- PASS in `out/lab/20261219-183154` (`space_allies`, 124 s, 0 faults on both host and guest, covering landing, mirrored colony cities, and allied raid defense).

## History
- 2026-12-19: opened and patched in `2e06ef96`, `64b89bc0`, and `b6beca4c`; verified live in `out/lab/20261219-183154`.
- 2026-12-19: released in 0.8.9.
